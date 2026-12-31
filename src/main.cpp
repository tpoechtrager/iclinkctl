// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#include "iclinkctl.h"

#include <cerrno>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

void usage(std::ostream &output) {
  output << "usage: iclinkctl info\n"
         << "       iclinkctl watch [seconds]\n"
         << "       iclinkctl recover\n"
         << "       iclinkctl set-pump <0..100>\n";
}

bool parseUnsigned(const char *text, unsigned *value) {
  /* Reject negative, trailing, overflow, and unreasonably large durations. */
  char *end = 0;
  const unsigned long parsed = std::strtoul(text, &end, 10);
  if (!text[0] || errno == ERANGE || *end || parsed > 3600)
    return false;
  *value = static_cast<unsigned>(parsed);
  return true;
}

int watch(iclinkctl::Hub &hub, unsigned seconds, std::string *error) {
  if (!hub.ensureStreaming(error))
    return 1;
  const std::chrono::steady_clock::time_point deadline =
    std::chrono::steady_clock::now()
    + std::chrono::seconds(seconds ? seconds : 60);
  uint16_t temperature = 0;
  uint16_t rpm = 0;
  while (std::chrono::steady_clock::now() < deadline) {
    iclinkctl::Frame frame;
    bool timedOut = false;
    if (!hub.poll(&frame, &timedOut, error))
      return 1;
    if (timedOut || !frame.usable)
      continue;
    const iclinkctl::Physical quantity = iclinkctl::physical(frame);
    if (quantity == iclinkctl::TEMPERATURE)
      temperature = frame.value;
    else if (quantity == iclinkctl::ROTATION)
      rpm = frame.value;
    if (temperature && rpm) {
      /* Frames are asynchronous; print only when both channels are current. */
      std::cout << std::fixed << std::setprecision(1)
                << "coolant " << temperature / 10.0 << " C  pump "
                << rpm << " RPM\n";
      temperature = 0;
      rpm = 0;
    }
  }
  std::cout << "tx " << hub.sent() << "  rx " << hub.received()
            << "  timeouts " << hub.timeouts() << "\n";
  return 0;
}

} // unnamed namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    usage(std::cerr);
    return 2;
  }
  const std::string operation = argv[1];
  if (operation == "info") {
    if (argc != 2) {
      usage(std::cerr);
      return 2;
    }
    std::cout << "VID 0x1B1C PID 0x0C3F interface 0\n";
    std::cout << "request 513 bytes  reply 512 bytes\n";
    return 0;
  }

  iclinkctl::Hub hub;
  std::string error;
  if (!hub.open(&error)) {
    std::cerr << error << "\n";
    return 1;
  }
  int result = 0;
  if (operation == "watch") {
    unsigned seconds = 5;
    if (argc > 3 || (argc == 3 && !parseUnsigned(argv[2], &seconds))) {
      usage(std::cerr);
      return 2;
    }
    result = watch(hub, seconds, &error);
  } else if (operation == "recover") {
    if (!hub.ensureStreaming(&error))
      result = 1;
    else
      std::cout << "hub is streaming\n";
  } else if (operation == "set-pump") {
    unsigned percent = 0;
    if (argc != 3 || !parseUnsigned(argv[2], &percent)
        || percent > 100) {
      usage(std::cerr);
      return 2;
    }
    uint16_t beforeRPM = 0;
    if (!hub.readPump(3, &beforeRPM, &error))
      result = 1;
    else {
      const unsigned fromPercent =
        iclinkctl::percentFromRPM(beforeRPM);
      const unsigned wait =
        iclinkctl::rampSeconds(fromPercent, percent);
      std::cout << "before " << beforeRPM << " RPM; waiting "
                << wait << " seconds after the write\n";
      if (!hub.setPumpPercent(percent, &error))
        result = 1;
      else {
        std::this_thread::sleep_for(std::chrono::seconds(wait));
        uint16_t afterRPM = 0;
        if (!hub.readPump(3, &afterRPM, &error)) {
          result = 1;
        } else {
          const unsigned wantedRPM = iclinkctl::expectedRPM(percent);
          const unsigned tolerance = 150;
          std::cout << "after " << afterRPM << " RPM; expected "
                    << wantedRPM << " RPM\n";
          if ((afterRPM > wantedRPM + tolerance)
              || (wantedRPM > afterRPM + tolerance)) {
            /*
             * A transferred write is not success. The measured failure path
             * always attempts the known-safe 100% state before returning.
             */
            error = "pump write was not applied; restoring 100%";
            std::string restoreError;
            if (!hub.setPumpPercent(100, &restoreError)) {
              error += "; restore failed: " + restoreError;
            }
            result = 1;
          } else {
            std::cout << "pump set to " << percent << "% (verified)\n";
          }
        }
      }
    }
  } else {
    usage(std::cerr);
    return 2;
  }
  if (result) {
    std::cerr << error << "\n";
    return 1;
  }
  return 0;
}
