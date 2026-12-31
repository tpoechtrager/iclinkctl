// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#ifndef ICLINKCTL_SRC_PROTOCOL_H
#define ICLINKCTL_SRC_PROTOCOL_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace iclinkctl {

typedef std::array<uint8_t, 513> Request;
typedef std::array<uint8_t, 512> Reply;
typedef std::vector<uint8_t> Bytes;

/* The transport carries a 513-byte output report, including report ID 0. */
static const uint16_t VendorID = 0x1B1C;
static const uint16_t ProductID = 0x0C3F;
static const uint8_t InterfaceNumber = 0;
static const uint8_t ReportID = 0;
static const unsigned PollIntervalMilliseconds = 125;
static const unsigned ReadTimeoutMilliseconds = 250;
static const uint8_t PumpSubdevice = 13;
static const uint8_t BlockFixSpeed = 0x07;

enum Physical {
  UNKNOWN_PHYSICAL,
  TEMPERATURE,
  ROTATION
};

enum State {
  UNKNOWN_STATE,
  STREAMING,
  DEGRADED
};

struct Frame {
  /* `raw` is always normalized to the documented 512-byte logical frame. */
  Reply raw;
  size_t length;
  uint8_t command;
  uint8_t status;
  uint8_t channel;
  uint8_t marker;
  uint8_t kind;
  uint16_t value;
  bool sensor;
  bool alternate;
  bool usable;
  bool degraded;
};

/* A command keeps its route argument and optional payload (byte 6..). */
struct Command {
  uint8_t command;
  uint8_t argument;
  uint8_t argument2;
  Bytes payload;

  Command(uint8_t commandValue, uint8_t argumentValue,
          uint8_t argument2Value);
  Command(uint8_t commandValue, uint8_t argumentValue,
          uint8_t argument2Value, const Bytes &payloadValue);
};

bool buildRequest(uint8_t command, uint8_t argument, uint8_t argument2,
                  const Bytes &payload, Request *request,
                  std::string *error);
/* Parse the 512-byte logical frame after transport normalization. */
bool parseFrame(const uint8_t *data, size_t length, Frame *frame);
Physical physical(const Frame &frame);
/* The documented temperature/rotation poll, in wire order. */
const std::array<std::array<uint8_t, 3>, 8> &pollCycle();
/* A bare block write is accepted but ignored without this prelude. */
const std::array<std::array<uint8_t, 3>, 10> &pumpPrelude();
/* Recovery writes the full session startup and resets the pump to 100%. */
std::vector<Command> startupSequence();
Request pumpRequest(unsigned percent);
/* Interpolate the measured percentage/RPM curve, respecting the floor. */
unsigned expectedRPM(unsigned percent);
/* Best-fit percentage for display only; the device does not report it. */
unsigned percentFromRPM(unsigned rpm);
/* Conservative 0.5 s per point plus startup lag. */
unsigned rampSeconds(unsigned fromPercent, unsigned toPercent);
std::string commandName(uint8_t command);

} // namespace iclinkctl

#endif
