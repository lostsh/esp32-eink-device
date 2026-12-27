// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

void testGpsEngine();

// A track of the SD card, read strictly: well-formed, times that only increase. Number of points, -1 if it is not
// valid.
int trackPoints(const std::string &path);
