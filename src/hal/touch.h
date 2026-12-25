// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace touch {

// Connects the GT911 controller to LVGL. Returns its name, or nullptr if it does not answer.
const char *begin();
bool homePressed();
// Before a deep sleep or a power cut. Only a restart wakes the controller.
void sleep();

// Touch panel asleep while the device stays on: 3 mA less. False if there is no controller.
bool doze();
void wake();
bool asleep();

}  // namespace touch
