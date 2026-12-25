#include <Arduino.h>

#include "core/app_manager.h"
#include "feeds/service.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "mesh/service.h"

// LVGL et le rendu e-ink s'exécutent dans loop() ; 8 Ko par défaut, c'est juste.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() {
  power::resumeOff();
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  // Journal perdu plutôt qu'attendu si le PC ne lit pas. Écrire avec log_i()/log_e() seulement :
  // avec ce réglage, un Serial.print() plus long que le tampon peut bloquer.
  Serial.setTxTimeoutMs(0);
  Serial.setDebugOutput(true);
  hal::begin();
  if (!hal::status().display) {
    log_e("écran introuvable, arrêt");
    for (;;) delay(1000);
  }
  feeds::begin();
  messaging::begin();
  app_manager::begin();
}

void loop() {
  app_manager::update();
  messaging::update();
  power::idle(app_manager::busy());
}
