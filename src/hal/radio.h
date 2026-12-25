#pragma once
#include <Dispatcher.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "hal.h"

// SX1262 sur le canal MeshCore Europe. begin() met en écoute ; ensuite seule la tâche mesh
// s'en sert, à travers messaging::Gate qui décide si une émission est permise.
namespace radio {

bool begin();
hal::RadioStats stats();

mesh::Radio &driver();
void attach(TaskHandle_t task);  // tâche réveillée à chaque interruption de la radio
bool interruptPending();  // un paquet attend d'être lu, ou une émission est finie
bool deaf();              // l'écoute n'a pas pu reprendre, la tâche mesh doit réessayer
bool setPower(int dbm);
// Bruit radio brut, pour créer une clé. Lent : 10 ms par octet.
void noise(uint8_t *out, size_t size);

// Pendant le test de bus, la tâche mesh appelle stressOnce() sans arrêt au lieu de travailler.
void setStress(bool on);
bool stressing();
void stressOnce();
void stressCounters(uint32_t *ops, uint32_t *errors);

}  // namespace radio
