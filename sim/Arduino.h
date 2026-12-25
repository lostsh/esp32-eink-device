#pragma once
// The bare minimum to compile lib/MeshCore and Crypto on PC.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Stream.h"

// Required by Crypto's random generator, which is not used.
inline unsigned long millis() { return 0; }
inline unsigned long micros() { return 0; }
