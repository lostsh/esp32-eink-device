// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

// Milliseconds before messaging needs the CPU: 0 if it is working, UINT32_MAX if only a radio
// packet can wake it. Read it again right before going to sleep: a packet that already arrived
// also restarts the mesh task, whose interrupt may have been lost during sleep.
// The wait may end with a write: call messaging::update().
uint32_t meshIdleMs();
