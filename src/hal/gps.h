#pragma once

// The GPS shares the radio's power supply and is not used. The MIA-M10Q can be put to sleep over its
// serial link; the L76K cannot, only cutting the radio turns it off (spi_bus.h).
namespace gps {

// Task of a few seconds; the result goes to the log.
void sleepAsync();

}  // namespace gps
