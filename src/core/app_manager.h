// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "app.h"

namespace app_manager {

void begin();
// Call in a loop from the task that owns LVGL.
void update();
// The change is applied by the next update(): safe to call from an LVGL event.
void open(const AppInfo &app);
void goHome();
// On the next update(): closes the app (which saves in onExit), shows the power-off image
// and cuts the power. `note`: text added to the image, a constant.
void shutdown(const char *note = nullptr);
// The foreground app has work in progress, or an app change is pending.
bool busy();

}  // namespace app_manager
