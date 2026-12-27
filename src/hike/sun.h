// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <time.h>

namespace hike {

// Sunset of the current day (in local time) at this place, UTC. 0 if the sun does not set or does not rise.
time_t sunset(double latitude, double longitude, time_t now);

}  // namespace hike
