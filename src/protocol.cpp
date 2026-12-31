// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#include "protocol.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace iclinkctl {
namespace {

static const uint8_t CommandWriteBuffer = 0x06;
static const uint8_t StatusOK = 0x00;
static const uint8_t StatusOKVariant = 0x03;
static const uint8_t MarkSensor = 0x1A;
static const uint8_t MarkAlternate = 0x51;
static const uint8_t MarkDegraded = 0x0C;
static const uint8_t ChannelTemperature = 0x10;
static const uint8_t ChannelRotation = 0x25;
/* Sensor value: unsigned little-endian 16-bit at logical offset 47. */
static const size_t ValueOffset = 47;

Command command(uint8_t commandValue, uint8_t argument, uint8_t argument2) {
  return Command(commandValue, argument, argument2);
}

Command command(uint8_t commandValue, uint8_t argument, uint8_t argument2,
                const char *payload) {
  /* The byte strings are written as compact hexadecimal. */
  Bytes bytes;
  const char *cursor = payload;
  while (*cursor) {
    unsigned value = 0;
    std::istringstream input(std::string(cursor, 2));
    input >> std::hex >> value;
    bytes.push_back(static_cast<uint8_t>(value));
    cursor += 2;
    while (*cursor == ' ')
      ++cursor;
  }
  return Command(commandValue, argument, argument2, bytes);
}

} // unnamed namespace

Command::Command(uint8_t commandValue, uint8_t argumentValue,
                 uint8_t argument2Value)
  : command(commandValue), argument(argumentValue),
    argument2(argument2Value) {
}

Command::Command(uint8_t commandValue, uint8_t argumentValue,
                 uint8_t argument2Value, const Bytes &payloadValue)
  : command(commandValue), argument(argumentValue),
    argument2(argument2Value), payload(payloadValue) {
}

bool buildRequest(uint8_t command, uint8_t argument, uint8_t argument2,
                  const Bytes &payload, Request *request,
                  std::string *error) {
  if (!request) {
    if (error)
      *error = "request output is null";
    return false;
  }
  if (payload.size() > request->size() - 6) {
    if (error)
      *error = "request payload is too large";
    return false;
  }
  request->fill(0);
  /* Only the argument bytes differ for read requests; payloads start at 6. */
  (*request)[0] = ReportID;
  (*request)[2] = 0x01;
  (*request)[3] = command;
  (*request)[4] = argument;
  (*request)[5] = argument2;
  std::copy(payload.begin(), payload.end(), request->begin() + 6);
  return true;
}

bool parseFrame(const uint8_t *data, size_t length, Frame *frame) {
  if (!frame || !data || length < 8 || data[0] != 0 || data[1] != 0)
    return false;
  const size_t copied = std::min(length, frame->raw.size());
  std::fill(frame->raw.begin(), frame->raw.end(), 0);
  std::copy(data, data + copied, frame->raw.begin());
  frame->length = copied;
  frame->command = data[2];
  frame->status = data[3];
  frame->channel = data[4];
  frame->marker = data[5];
  frame->kind = data[6];
  frame->sensor = frame->kind == MarkSensor && length >= ValueOffset + 2;
  frame->alternate = (frame->kind == MarkAlternate
                      && length >= ValueOffset + 2);
  frame->value = 0;
  if (length >= ValueOffset + 2) {
    frame->value = static_cast<uint16_t>(data[ValueOffset])
                   | static_cast<uint16_t>(data[ValueOffset + 1] << 8);
  }
  const bool statusOK = (frame->status == StatusOK
                         || frame->status == StatusOKVariant);
  /* Status 0x03 is the normal variant, not an error condition. */
  frame->usable = (frame->sensor || frame->alternate) && statusOK;
  frame->degraded = (frame->kind == MarkDegraded
                     && frame->status == 0x01
                     && frame->channel == 0x00);
  return true;
}

Physical physical(const Frame &frame) {
  if (frame.sensor) {
    if (frame.channel == ChannelTemperature
        && frame.value >= 25 && frame.value <= 900)
      return TEMPERATURE;
    if (frame.channel == ChannelRotation
        && frame.value > 0 && frame.value <= 6000)
      return ROTATION;
  }
  return UNKNOWN_PHYSICAL;
}

const std::array<std::array<uint8_t, 3>, 8> &pollCycle() {
  /* Route 0x01 is the live cooler route on the measured firmware. */
  static const std::array<std::array<uint8_t, 3>, 8> Cycle = {{
    {{0x0D, 0x01, 0x17}}, {{0x09, 0x01, 0x00}},
    {{0x08, 0x01, 0x00}}, {{0x05, 0x01, 0x01}},
    {{0x0D, 0x01, 0x21}}, {{0x09, 0x01, 0x00}},
    {{0x08, 0x01, 0x00}}, {{0x05, 0x01, 0x01}}
  }};
  return Cycle;
}

const std::array<std::array<uint8_t, 3>, 10> &pumpPrelude() {
  static const std::array<std::array<uint8_t, 3>, 10> Prelude = {{
    {{0x0D, 0x01, 0x17}}, {{0x09, 0x01, 0x00}},
    {{0x08, 0x01, 0x00}}, {{0x05, 0x01, 0x01}},
    {{0x0D, 0x01, 0x21}}, {{0x09, 0x01, 0x00}},
    {{0x08, 0x01, 0x00}}, {{0x05, 0x01, 0x01}},
    {{0x0D, 0x01, 0x18}}, {{0x09, 0x01, 0x00}}
  }};
  return Prelude;
}

std::vector<Command> startupSequence() {
  /* Order and payloads are byte-sensitive; the hash is checked in tests. */
  return std::vector<Command>{
    command(0x02, 0x03, 0x00),
    command(0x01, 0x03, 0x00, "02"),
    command(0x0D, 0x00, 0x24),
    command(0x0D, 0x00, 0x36),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x01, 0x03, 0x00, "01"),
    command(0x02, 0x5A, 0x00),
    command(0x02, 0x55, 0x00),
    command(0x02, 0x11, 0x00),
    command(0x02, 0x12, 0x00),
    command(0x02, 0x03, 0x00),
    command(0x02, 0x13, 0x00),
    command(0x02, 0x14, 0x00),
    command(0x01, 0x03, 0x00, "02"),
    command(0x02, 0x11, 0x00),
    command(0x02, 0x11, 0x00),
    command(0x02, 0x12, 0x00),
    command(0x02, 0x03, 0x00),
    command(0x02, 0x13, 0x00),
    command(0x02, 0x14, 0x00),
    command(0x0D, 0x00, 0x21),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x36),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x17),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x07),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x61, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x60, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x66, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x63, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x64, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x65, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x62, "6D"),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x02, 0x65, 0x00),
    command(0x02, 0x65, 0x00),
    command(0x0D, 0x00, 0x1F),
    command(0x09, 0x00, 0x00),
    command(0x08, 0x00, 0x00),
    command(0x05, 0x01, 0x00),
    command(0x0D, 0x00, 0x1F),
    command(0x09, 0x00, 0x00),
    command(0x06, 0x00, 0x1F,
            "0000000E000EE803E803E803E803E803E803E803"
            "E803E803E803E803E803E803E803"),
    command(0x05, 0x01, 0x00),
    command(0x02, 0xCE, 0x00),
    command(0x02, 0x36, 0x00),
    command(0x0D, 0x00, 0x22),
    command(0x06, 0x00, 0x02, "00000012"),
    command(0x0D, 0x01, 0x1E),
    command(0x09, 0x01, 0x00),
    command(0x06, 0x01, 0x12,
            "0000000D000E00000000000000000000000000011A"),
    command(0x05, 0x01, 0x01),
    command(0x15, 0x01, 0x00),
    command(0x06, 0x00, 0x3E, "00000012"),
    command(0x0D, 0x01, 0x18),
    command(0x09, 0x01, 0x00),
    command(0x06, 0x01, 0x07, "0000000700010D0064")
  };
}

Request pumpRequest(unsigned percent) {
  /* block, count, subdevice, reserved byte, then little-endian percent. */
  Bytes payload;
  payload.push_back(0);
  payload.push_back(0);
  payload.push_back(0);
  payload.push_back(BlockFixSpeed);
  payload.push_back(0);
  payload.push_back(1);
  payload.push_back(PumpSubdevice);
  payload.push_back(0);
  payload.push_back(static_cast<uint8_t>(percent));
  payload.push_back(static_cast<uint8_t>(percent >> 8));
  Request request;
  std::string error;
  buildRequest(CommandWriteBuffer, 0x01, BlockFixSpeed, payload,
               &request, &error);
  return request;
}

unsigned expectedRPM(unsigned percent) {
  /* Measured curve points; interpolate only between verified measurements. */
  static const unsigned Percents[] = {
    32, 35, 40, 50, 60, 70, 80, 90, 100
  };
  static const unsigned RPMs[] = {
    1452, 1560, 1709, 1987, 2240, 2461, 2659, 2835, 2991
  };
  if (percent <= 31)
    return 1430;
  if (percent >= 100)
    return RPMs[8];
  for (size_t i = 0; i + 1 < 9; ++i) {
    if (percent < Percents[i] || percent > Percents[i + 1])
      continue;
    const unsigned percentSpan = Percents[i + 1] - Percents[i];
    const unsigned rpmSpan = RPMs[i + 1] - RPMs[i];
    return RPMs[i] + rpmSpan * (percent - Percents[i]) / percentSpan;
  }
  return RPMs[8];
}

unsigned percentFromRPM(unsigned rpm) {
  /*
   * This is an estimate for UI state. Percentages below the firmware floor
   * cannot be distinguished from RPM because several settings collapse there.
   */
  if (!rpm)
    return 0;
  if (rpm <= expectedRPM(31))
    return 31;
  if (rpm >= expectedRPM(100))
    return 100;
  unsigned bestPercent = 32;
  unsigned bestDistance = 6000;
  for (unsigned percent = 32; percent <= 100; ++percent) {
    const unsigned expected = expectedRPM(percent);
    const unsigned distance = (rpm > expected)
                            ? rpm - expected
                            : expected - rpm;
    if (distance < bestDistance) {
      bestDistance = distance;
      bestPercent = percent;
    }
  }
  return bestPercent;
}

unsigned rampSeconds(unsigned fromPercent, unsigned toPercent) {
  /* About 0.5 s per point plus startup lag, rounded conservatively up. */
  const unsigned points = (fromPercent > toPercent)
                        ? fromPercent - toPercent
                        : toPercent - fromPercent;
  return 3 + (points + 1) / 2;
}

std::string commandName(uint8_t command) {
  std::ostringstream output;
  output << "0x" << std::uppercase << std::hex << std::setfill('0')
         << std::setw(2) << static_cast<unsigned>(command);
  return output.str();
}

} // namespace iclinkctl
