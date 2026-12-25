#pragma once
// Faults of the simulated SD card.
#include <stdint.h>

namespace storage {
namespace sim {
extern bool failing;        // card removed: everything fails
extern int sectorsLeft;     // power cut after this many written sectors, -1: never
extern int written;         // sectors written since the start
extern uint32_t freeBytes;  // UINT32_MAX: no limit
}  // namespace sim
}  // namespace storage
