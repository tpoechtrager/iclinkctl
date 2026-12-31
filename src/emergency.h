// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#ifndef ICLINKCTL_SRC_EMERGENCY_H
#define ICLINKCTL_SRC_EMERGENCY_H

#include <chrono>

namespace iclinkctl {

/* Coolant temperatures are in tenths of a degree Celsius. */
static const unsigned FullSpeedTemperature = 550;
static const unsigned FullSpeedRelease = 500;
static const unsigned CriticalTemperature = 600;
static const unsigned CriticalRelease = 590;

/*
 * Becomes active once `delay` has passed since the temperature reached
 * `trigger`, and stays so until it drops below `release`.
 */
class TemperatureLatch {
public:
  TemperatureLatch(unsigned trigger, unsigned release,
                   std::chrono::seconds delay)
    : trigger_(trigger), release_(release), delay_(delay), hot_(false) {}

  bool update(unsigned temperature,
              std::chrono::steady_clock::time_point now) {
    if (temperature < release_)
      hot_ = false;
    else if (!hot_ && temperature >= trigger_) {
      hot_ = true;
      since_ = now;
    }
    return hot_ && now - since_ >= delay_;
  }

  void reset() { hot_ = false; }

private:
  unsigned trigger_;
  unsigned release_;
  std::chrono::seconds delay_;
  bool hot_;
  std::chrono::steady_clock::time_point since_;
};

} // namespace iclinkctl

#endif
