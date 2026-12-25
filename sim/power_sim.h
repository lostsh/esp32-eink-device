#pragma once
// Matériel factice de la veille et de l'extinction, piloté par test_power.cpp.
#include <time.h>

#include "hal/power.h"

struct PowerSim {
  bool usb = false;
  bool meshListening = false;
  bool homeHeld = false;        // appui long sur le bouton de façade
  const char *mustTurnOff = nullptr;
  const char *capture = nullptr;  // enregistre l'écran sous ce nom au moment de la coupure
  int offCalls = 0;
  int refreshesAtOff = 0;       // rafraîchissements déjà faits quand l'alimentation est coupée
  bool clockValid = false;
  tm clock = {};
};
extern PowerSim powerSim;
