// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#ifndef ICLINKCTL_SRC_ICLINKCTL_H
#define ICLINKCTL_SRC_ICLINKCTL_H

#include "protocol.h"

#include <chrono>
#include <string>

#include <libusb-1.0/libusb.h>

namespace iclinkctl {

class Hub {
public:
  /* Owns one libusb context and one claimed command interface. */
  Hub();
  ~Hub();

  /* Opens interface 0; iCUE or another owner must release it first. */
  bool open(std::string *error);
  void close();
  /* Probe first; replay the 89-command writing recovery only when needed. */
  bool ensureStreaming(std::string *error);
  /* Writes the documented session state and resets pump speed to 100%. */
  bool startup(std::string *error);
  /* Sends one paced poll command and returns a timeout explicitly. */
  bool poll(Frame *frame, bool *timedOut, std::string *error);
  /* Clamps only by rejecting values outside 0..100 and repeats the write. */
  bool setPumpPercent(unsigned percent, std::string *error);
  /* Averages channel 0x25 frames over the given measurement window. */
  bool readPump(unsigned seconds, uint16_t *rpm, std::string *error);
  /* Sends one normalized 513-byte request and validates transfer length. */
  bool send(const Request &request, std::string *error);

  unsigned long sent() const;
  unsigned long received() const;
  unsigned long timeouts() const;

private:
  bool sendCommand(const Command &command, std::string *error);
  bool sendPoll(const Command &command, std::string *error);
  bool read(Frame *frame, unsigned timeoutMilliseconds, bool *timedOut,
            std::string *error);
  bool probe(unsigned seconds, bool *healthy, std::string *error);

  libusb_context *context;
  libusb_device_handle *handle;
  libusb_device *device;
  int interfaceNumber;
  uint8_t inEndpoint;
  uint8_t outEndpoint;
  bool claimed;
  unsigned long sentCount;
  unsigned long receivedCount;
  unsigned long timeoutCount;
  size_t pollIndex;
  std::chrono::steady_clock::time_point nextPoll;
};

} // namespace iclinkctl

#endif
