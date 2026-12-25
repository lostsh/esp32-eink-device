#pragma once
// Interface matérielle vue par les apps. Aucun type Arduino ici : le simulateur
// (sim/) fournit une seconde implémentation.
#include <stdint.h>

namespace hal {

struct Status {
  bool expander = false;
  bool display = false;
  bool rtc = false;
  bool gauge = false;
  bool charger = false;
  bool sd = false;
  bool radio = false;
  const char *touch = nullptr;  // nom du contrôleur détecté, nullptr si aucun
  uint32_t sdSizeMb = 0;
};

struct Battery {
  bool valid = false;
  int percent = 0;
  int millivolts = 0;
  int milliamps = 0;  // positif en charge
};

struct RadioStats {
  uint32_t packets = 0;
  uint32_t errors = 0;
  float rssi = 0;
  float snr = 0;
};

struct BusTest {
  enum State : uint8_t { Idle, Running, Passed, Failed };
  State state = Idle;
  uint32_t sdErrors = 0;
  uint32_t radioOps = 0;
  uint32_t radioErrors = 0;
  uint32_t millis = 0;
};

// Initialise tout le matériel, écran et entrée LVGL compris.
void begin();
const Status &status();

Battery battery();
RadioStats radioStats();
// Radio et GPS partagent leur alimentation. Le changement est enregistré, puis l'appareil redémarre.
bool radioWanted();
void setRadio(bool on);

// Écrit puis relit un fichier sur la SD pendant que la radio est sollicitée sans arrêt.
bool startBusTest();
BusTest busTest();

int backlight();  // 0 (éteint) à 3
void setBacklight(int level);

// Le prochain rafraîchissement remplace proprement un écran par un autre.
void requestQualityRefresh();
// Le prochain rafraîchissement efface complètement la dalle (supprime le ghosting).
void requestCleanRefresh();

// Vrai une fois par appui bref sur le bouton latéral, ou sur la touche tactile « home ».
bool homePressed();
// Vrai une fois quand le bouton latéral est maintenu.
bool homeHeld();

uint32_t freeHeap();
uint32_t freePsram();

}  // namespace hal
