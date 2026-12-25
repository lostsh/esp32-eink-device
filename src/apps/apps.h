// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/app.h"

namespace apps {

extern const AppInfo launcher;
extern const AppInfo reader;
extern const AppInfo mesh;
extern const AppInfo dashboard;
extern const AppInfo gps;
extern const AppInfo settings;
extern const AppInfo clockSetup;  // manual clock setting
extern const AppInfo radioPower;  // MeshCore radio on or off
extern const AppInfo offImage;    // choice of the power-off image
extern const AppInfo sleeping;    // status over the power-off image, opened by app_manager only
extern const AppInfo powerOff;    // confirmation before powering off

}  // namespace apps
