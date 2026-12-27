// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Fake sleep and power-off hardware, driven by test_power.cpp.
#include <time.h>

#include "hal/power.h"

struct PowerSim {
  bool usb = false;
  bool meshListening = false;
  bool homeHeld = false;  // side button held
  bool touchAsleep = false, lightPaused = false;
  bool sleepsAlone = false;  // sleep screen without a touch; off so that the other tests can wait
  const char *mustTurnOff = nullptr;
  const char *capture = nullptr;  // saves the screen under this name when the power is cut
  int offCalls = 0;
  int refreshesAtOff = 0;  // refreshes already done when the power is cut
  bool unstable = false;   // several restarts in a row
  bool clockValid = false;
  tm clock = {};
};
extern PowerSim powerSim;
