// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#include "emergency.h"
#include "protocol.h"
#include "schedule.h"

#include <cstdint>
#include <iostream>

namespace {

int failures = 0;

void check(bool condition, const char *name) {
  if (condition)
    return;
  std::cerr << "failed: " << name << "\n";
  ++failures;
}

uint64_t startupHash(const std::vector<iclinkctl::Command> &sequence) {
  /*
   * Hash the whole startup sequence, including payload lengths. The expected
   * value catches reordered, dropped, and changed bytes.
   */
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < sequence.size(); ++i) {
    iclinkctl::Bytes bytes;
    bytes.push_back(sequence[i].command);
    bytes.push_back(sequence[i].argument);
    bytes.push_back(sequence[i].argument2);
    bytes.push_back(static_cast<uint8_t>(sequence[i].payload.size()));
    bytes.insert(bytes.end(), sequence[i].payload.begin(),
                 sequence[i].payload.end());
    for (size_t byteIndex = 0; byteIndex < bytes.size(); ++byteIndex) {
      hash ^= bytes[byteIndex];
      hash *= UINT64_C(1099511628211);
    }
  }
  return hash;
}

} // unnamed namespace

int main() {
  iclinkctl::Request request;
  iclinkctl::Bytes payload;
  payload.push_back(1);
  payload.push_back(0x0D);
  std::string error;
  check(iclinkctl::buildRequest(0x06, 0x01, 0x07, payload,
                              &request, &error),
        "request build");
  check(request.size() == 513, "request length");
  check(request[2] == 1 && request[3] == 6 && request[4] == 1
        && request[5] == 7 && request[6] == 1 && request[7] == 0x0D,
        "request fields");

  iclinkctl::Reply reply;
  reply.fill(0);
  reply[2] = 0x08;
  reply[3] = 0x03;
  reply[4] = 0x25;
  reply[6] = 0x1A;
  reply[47] = 0x97;
  reply[48] = 0x09;
  iclinkctl::Frame frame;
  check(iclinkctl::parseFrame(reply.data(), reply.size(), &frame),
        "frame parse");
  check(frame.usable && frame.value == 2455, "frame value");
  check(iclinkctl::physical(frame) == iclinkctl::ROTATION,
        "frame physical quantity");
  reply[0] = 1;
  check(!iclinkctl::parseFrame(reply.data(), reply.size(), &frame),
        "frame header");
  const std::vector<iclinkctl::Command> startup =
    iclinkctl::startupSequence();
  check(startup.size() == 89, "startup length");
  const uint64_t hash = startupHash(startup);
  check(hash == UINT64_C(0xF2BEBE7FA3884756), "startup bytes");

  const iclinkctl::Request pump = iclinkctl::pumpRequest(55);
  check(pump[3] == 0x06 && pump[5] == 0x07, "pump command");
  check(pump[14] == 55 && pump[15] == 0, "pump value");
  check(iclinkctl::expectedRPM(60) == 2240, "expected RPM");
  check(iclinkctl::percentFromRPM(2940) == 97, "estimated percent");
  check(iclinkctl::rampSeconds(97, 60) == 22, "ramp duration");

  check(iclinkctl::inTimeWindow(23 * 60, 22 * 60, 7 * 60)
        && iclinkctl::inTimeWindow(0, 22 * 60, 7 * 60)
        && !iclinkctl::inTimeWindow(7 * 60, 22 * 60, 7 * 60)
        && !iclinkctl::inTimeWindow(12 * 60, 22 * 60, 7 * 60),
        "window across midnight");
  check(iclinkctl::inTimeWindow(8 * 60, 8 * 60, 9 * 60)
        && !iclinkctl::inTimeWindow(9 * 60, 8 * 60, 9 * 60),
        "window bounds");
  unsigned minute = 0;
  check(iclinkctl::parseClock(L"7", &minute) && minute == 7 * 60,
        "clock hour");
  check(iclinkctl::parseClock(L"2230", &minute) && minute == 22 * 60 + 30,
        "clock minutes");
  check(!iclinkctl::parseClock(L"2400", &minute)
        && !iclinkctl::parseClock(L"1260", &minute), "clock range");

  iclinkctl::TemperatureLatch latch(550, 500, std::chrono::seconds(3));
  const std::chrono::steady_clock::time_point start;
  const std::chrono::seconds second(1);
  check(!latch.update(549, start) && !latch.update(550, start)
        && !latch.update(550, start + 2 * second), "latch delay");
  check(latch.update(550, start + 3 * second), "latch trigger");
  check(latch.update(500, start + 4 * second), "latch hysteresis");
  check(!latch.update(499, start + 5 * second)
        && !latch.update(549, start + 60 * second), "latch release");
  return failures ? 1 : 0;
}
