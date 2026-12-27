// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Faults of the simulated SD card.
#include <stdint.h>

namespace storage {
namespace sim {
extern bool failing;        // card removed: everything fails
extern int sectorsLeft;     // power cut after this many written sectors, -1: never
extern int written;         // sectors written since the start
extern uint32_t freeBytes;  // UINT32_MAX: no limit
// Sectors of 512 bytes read by File, and those of the allocation table (clusters of 32 KB) that its seeks read:
// FatFs follows the chain of clusters from the current one, or from the first one to go back.
extern uint32_t readSectors, readCalls, tableSectors;
}  // namespace sim
}  // namespace storage
