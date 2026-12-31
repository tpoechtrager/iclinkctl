// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#include "iclinkctl.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <thread>

namespace iclinkctl {
namespace {

std::string libusbError(const char *operation, int status) {
  std::ostringstream output;
  output << operation << ": " << libusb_error_name(status);
  return output.str();
}

} // unnamed namespace

Hub::Hub()
  : context(0), handle(0), device(0), interfaceNumber(-1),
    inEndpoint(0), outEndpoint(0), claimed(false), sentCount(0),
    receivedCount(0), timeoutCount(0), pollIndex(0),
    nextPoll(std::chrono::steady_clock::time_point::min()) {
}

Hub::~Hub() {
  close();
}

bool Hub::open(std::string *error) {
  /* Claim interface 0 exclusively; the second HID interface is not queried. */
  close();
  int status = libusb_init(&context);
  if (status != LIBUSB_SUCCESS) {
    if (error)
      *error = libusbError("libusb initialization failed", status);
    return false;
  }

  libusb_device **devices = 0;
  const ssize_t count = libusb_get_device_list(context, &devices);
  if (count < 0) {
    if (error)
      *error = libusbError("USB device enumeration failed",
                           static_cast<int>(count));
    return false;
  }

  for (ssize_t i = 0; i < count && !device; ++i) {
    libusb_device_descriptor descriptor;
    status = libusb_get_device_descriptor(devices[i], &descriptor);
    if (status != LIBUSB_SUCCESS
        || descriptor.idVendor != VendorID
        || descriptor.idProduct != ProductID)
      continue;
    libusb_config_descriptor *config = 0;
    status = libusb_get_active_config_descriptor(devices[i], &config);
    if (status != LIBUSB_SUCCESS)
      continue;
    for (uint8_t interfaceIndex = 0;
         interfaceIndex < config->bNumInterfaces
         && !device; ++interfaceIndex) {
      const libusb_interface &interface = config->interface[interfaceIndex];
      for (int altIndex = 0; altIndex < interface.num_altsetting;
           ++altIndex) {
        const libusb_interface_descriptor &setting =
          interface.altsetting[altIndex];
        if (setting.bInterfaceNumber != InterfaceNumber)
          continue;
        /* Interface 0 is the command/data interface; interface 1 is idle. */
        device = devices[i];
        interfaceNumber = setting.bInterfaceNumber;
        libusb_ref_device(device);
        for (uint8_t endpointIndex = 0;
             endpointIndex < setting.bNumEndpoints; ++endpointIndex) {
          const libusb_endpoint_descriptor &endpoint =
            setting.endpoint[endpointIndex];
          if ((endpoint.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK)
              != LIBUSB_TRANSFER_TYPE_INTERRUPT)
            continue;
          if ((endpoint.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK)
              == LIBUSB_ENDPOINT_IN)
            inEndpoint = endpoint.bEndpointAddress;
          else
            outEndpoint = endpoint.bEndpointAddress;
        }
        break;
      }
    }
    libusb_free_config_descriptor(config);
  }
  libusb_free_device_list(devices, 1);

  if (!device || !inEndpoint) {
    if (error)
      *error = "LINK System Hub command interface not found";
    close();
    return false;
  }

  status = libusb_open(device, &handle);
  if (status != LIBUSB_SUCCESS) {
    if (error)
      *error = libusbError("device open failed", status);
    close();
    return false;
  }
  libusb_set_auto_detach_kernel_driver(handle, 1);
  status = libusb_claim_interface(handle, interfaceNumber);
  if (status != LIBUSB_SUCCESS) {
    if (error)
      *error = libusbError("claiming interface 0 failed", status);
    close();
    return false;
  }
  claimed = true;
  return true;
}

void Hub::close() {
  /* Release in reverse order so later opens do not see stale state. */
  if (handle) {
    if (claimed)
      libusb_release_interface(handle, interfaceNumber);
    libusb_close(handle);
  }
  if (device)
    libusb_unref_device(device);
  if (context)
    libusb_exit(context);
  context = 0;
  handle = 0;
  device = 0;
  interfaceNumber = -1;
  inEndpoint = 0;
  outEndpoint = 0;
  claimed = false;
}

bool Hub::send(const Request &request, std::string *error) {
  if (!handle) {
    if (error)
      *error = "device is not open";
    return false;
  }
  int transferred = 0;
  int status = LIBUSB_SUCCESS;
  uint8_t *payload = const_cast<uint8_t *>(request.data() + 1);
  const int payloadLength = static_cast<int>(request.size() - 1);
  /* HID report ID 0 is carried by the transport, not by the 512-byte body. */
  if (outEndpoint) {
    status = libusb_interrupt_transfer(
      handle, outEndpoint, payload, payloadLength, &transferred,
      ReadTimeoutMilliseconds);
  } else {
    status = libusb_control_transfer(
      handle,
      LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_CLASS
      | LIBUSB_RECIPIENT_INTERFACE,
      0x09, 0x0200, interfaceNumber,
      payload, static_cast<uint16_t>(payloadLength),
      ReadTimeoutMilliseconds);
    transferred = status;
  }
  if (status < 0) {
    if (error)
      *error = libusbError("HID write failed", status);
    return false;
  }
  const bool completeTransfer =
    transferred == payloadLength
    || (outEndpoint && transferred == payloadLength + 1);
  /* WinUSB can count the internally added report ID in transferred bytes. */
  if (!completeTransfer) {
    if (error) {
      std::ostringstream output;
      output << "short HID write: wrote " << transferred << " of "
             << payloadLength << " bytes";
      *error = output.str();
    }
    return false;
  }
  ++sentCount;
  return true;
}

bool Hub::read(Frame *frame, unsigned timeoutMilliseconds, bool *timedOut,
               std::string *error) {
  if (timedOut)
    *timedOut = false;
  if (!frame || !handle || !inEndpoint) {
    if (error)
      *error = "device or frame output is invalid";
    return false;
  }
  std::array<uint8_t, 513> raw;
  int transferred = 0;
  const int status = libusb_interrupt_transfer(
    handle, inEndpoint, raw.data(), static_cast<int>(raw.size()),
    &transferred, timeoutMilliseconds);
  if (status == LIBUSB_ERROR_TIMEOUT) {
    ++timeoutCount;
    if (timedOut)
      *timedOut = true;
    return true;
  }
  if (status < 0) {
    if (error)
      *error = libusbError("HID read failed", status);
    return false;
  }
  ++receivedCount;
  const uint8_t *data = raw.data();
  size_t length = static_cast<size_t>(transferred);
  std::array<uint8_t, 512> normalized;
  if (length == 512 && data[0] == 0 && data[1] != 0) {
    /*
     * Some HID backends strip a report ID from a logical 512-byte frame.
     * Restore the documented leading zero so all parsers use one layout.
     */
    normalized.fill(0);
    std::copy(data, data + 511, normalized.begin() + 1);
    data = normalized.data();
  }
  if (!parseFrame(data, length, frame)) {
    if (error) {
      std::ostringstream output;
      output << "invalid HID reply of " << length << " bytes:";
      for (size_t i = 0; i < length && i < 8; ++i) {
        output << " " << std::hex << std::uppercase << std::setfill('0')
               << std::setw(2) << static_cast<unsigned>(data[i]);
      }
      *error = output.str();
    }
    return false;
  }
  return true;
}

bool Hub::sendCommand(const Command &command, std::string *error) {
  Request request;
  if (!buildRequest(command.command, command.argument, command.argument2,
                    command.payload, &request, error))
    return false;
  return send(request, error);
}

bool Hub::sendPoll(const Command &command, std::string *error) {
  const std::chrono::steady_clock::time_point now =
    std::chrono::steady_clock::now();
  if (now < nextPoll)
    std::this_thread::sleep_until(nextPoll);
  if (!sendCommand(command, error))
    return false;
  /* Immediate request/read loops can otherwise exceed 1000 requests/s. */
  nextPoll = std::chrono::steady_clock::now()
             + std::chrono::milliseconds(PollIntervalMilliseconds);
  return true;
}

bool Hub::probe(unsigned seconds, bool *healthy, std::string *error) {
  /* One live channel is not healthy: speed-only is a documented idle state. */
  bool temperature = false;
  bool rotation = false;
  const std::chrono::steady_clock::time_point deadline =
    std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  size_t index = 0;
  while (std::chrono::steady_clock::now() < deadline) {
    const std::array<uint8_t, 3> &entry =
      pollCycle()[index++ % pollCycle().size()];
    if (!sendPoll(Command(entry[0], entry[1], entry[2]), error))
      return false;
    Frame frame;
    bool timedOut = false;
    if (!read(&frame, ReadTimeoutMilliseconds, &timedOut, error))
      return false;
    if (timedOut || !frame.usable)
      continue;
    const Physical quantity = physical(frame);
    temperature = temperature || quantity == TEMPERATURE;
    rotation = rotation || quantity == ROTATION;
    if (temperature && rotation) {
      *healthy = true;
      return true;
    }
  }
  *healthy = false;
  return true;
}

bool Hub::ensureStreaming(std::string *error) {
  bool healthy = false;
  if (!probe(2, &healthy, error))
    return false;
  if (healthy)
    return true;
  /* Never send the short init sequence; it can put an idle hub to sleep. */
  if (!startup(error))
    return false;
  std::this_thread::sleep_for(std::chrono::seconds(1));
  if (!probe(3, &healthy, error))
    return false;
  if (!healthy) {
    if (error)
      *error = "hub did not resume streaming after startup sequence";
    return false;
  }
  return true;
}

bool Hub::startup(std::string *error) {
  /*
   * This sequence writes configuration and ends at 100%. It is recovery-only
   * and must be preceded by a health probe that proves both channels are lost.
   */
  const std::vector<Command> sequence = startupSequence();
  for (size_t i = 0; i < sequence.size(); ++i) {
    if (!sendCommand(sequence[i], error))
      return false;
    Frame frame;
    bool timedOut = false;
    if (!read(&frame, 30, &timedOut, error))
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

bool Hub::poll(Frame *frame, bool *timedOut, std::string *error) {
  const std::array<uint8_t, 3> &entry =
    pollCycle()[pollIndex++ % pollCycle().size()];
  if (!sendPoll(Command(entry[0], entry[1], entry[2]), error))
    return false;
  return read(frame, ReadTimeoutMilliseconds, timedOut, error);
}

bool Hub::setPumpPercent(unsigned percent, std::string *error) {
  if (percent > 100) {
    if (error)
      *error = "pump percentage is outside 0..100";
    return false;
  }
  for (unsigned attempt = 0; attempt < 2; ++attempt) {
    /* The complete prelude and write are repeated as one idempotent unit. */
    if (attempt)
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    for (size_t i = 0; i < pumpPrelude().size(); ++i) {
      const std::array<uint8_t, 3> &entry = pumpPrelude()[i];
      if (!sendCommand(Command(entry[0], entry[1], entry[2]), error))
        return false;
      Frame frame;
      bool timedOut = false;
      if (!read(&frame, 30, &timedOut, error))
        return false;
    }
    if (!send(pumpRequest(percent), error))
      return false;
    Frame frame;
    bool timedOut = false;
    if (!read(&frame, 30, &timedOut, error))
      return false;
    if (timedOut) {
      if (error)
        *error = "pump write received no HID reply";
      return false;
    }
  }
  return true;
}

bool Hub::readPump(unsigned seconds, uint16_t *rpm, std::string *error) {
  if (!rpm) {
    if (error)
      *error = "RPM output is null";
    return false;
  }
  unsigned count = 0;
  unsigned long sum = 0;
  /* Average several channel-numbered frames to suppress ordinary RPM jitter. */
  const std::chrono::steady_clock::time_point deadline =
    std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    Frame frame;
    bool timedOut = false;
    if (!poll(&frame, &timedOut, error))
      return false;
    if (!timedOut && frame.usable && physical(frame) == ROTATION) {
      sum += frame.value;
      ++count;
    }
  }
  if (!count) {
    if (error)
      *error = "no pump speed frames received";
    return false;
  }
  *rpm = static_cast<uint16_t>(sum / count);
  return true;
}

unsigned long Hub::sent() const {
  return sentCount;
}

unsigned long Hub::received() const {
  return receivedCount;
}

unsigned long Hub::timeouts() const {
  return timeoutCount;
}

} // namespace iclinkctl
