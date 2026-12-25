#pragma once
// Le strict nécessaire pour compiler lib/MeshCore et Crypto sur PC.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Stream.h"

// Demandées par le générateur aléatoire de Crypto, qui n'est pas utilisé.
inline unsigned long millis() { return 0; }
inline unsigned long micros() { return 0; }
