#pragma once
#include "hal.h"

// SX1262 en écoute seule sur le canal MeshCore Europe. N'émet jamais.
namespace radio {

bool begin();
hal::RadioStats stats();

// Pendant le test de bus, la tâche radio enchaîne les commandes SPI.
void setStress(bool on);
void stressCounters(uint32_t *ops, uint32_t *errors);

}  // namespace radio
