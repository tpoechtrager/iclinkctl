// Copyright 2026 Thomas Poechtrager
// SPDX-License-Identifier: GPL-2.0-only

#ifndef ICLINKCTL_SRC_SCHEDULE_H
#define ICLINKCTL_SRC_SCHEDULE_H

#include <string>

namespace iclinkctl {

/*
 * All values are minutes since midnight. The window includes `start`, excludes
 * `end`, and may wrap past midnight. Equal values mean the whole day.
 */
inline bool inTimeWindow(unsigned minute, unsigned start, unsigned end) {
  if (start < end)
    return minute >= start && minute < end;
  if (start > end)
    return minute >= start || minute < end;
  return true;
}

/* Accepts the typed forms H, HH, HMM, and HHMM. */
inline bool parseClock(const std::wstring &digits, unsigned *minute) {
  if (digits.empty() || digits.size() > 4)
    return false;
  unsigned value = 0;
  for (size_t i = 0; i < digits.size(); ++i) {
    if (digits[i] < L'0' || digits[i] > L'9')
      return false;
    value = value * 10 + static_cast<unsigned>(digits[i] - L'0');
  }
  const bool hasMinutes = digits.size() > 2;
  const unsigned hours = hasMinutes ? value / 100 : value;
  const unsigned minutes = hasMinutes ? value % 100 : 0;
  if (hours > 23 || minutes > 59)
    return false;
  *minute = hours * 60 + minutes;
  return true;
}

} // namespace iclinkctl

#endif
