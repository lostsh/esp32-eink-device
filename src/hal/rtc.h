// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Device time: the PCF8563 keeps UTC while the board is off (backup cell),
// and the system time is derived from it. Time zone: Europe/Paris.
#include <time.h>

namespace rtc {

constexpr char kTimezone[] = "CET-1CEST,M3.5.0,M10.5.0/3";

// Sets the system time if the chip gives a credible one.
void begin();
// Local time. False until a reliable source has given the time.
bool now(tm *local);
// Manual setting, in local time. False if the date is rejected.
bool set(tm local);
// Same, from a UTC time (GPS).
bool setUtc(time_t utc);
// After an NTP sync: the system time is right, copy it to the chip.
void save();
// The internal oscillator drifts during sleep: call from time to time to realign on the crystal.
void resync();

}  // namespace rtc
