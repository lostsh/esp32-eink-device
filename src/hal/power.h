#pragma once
// Veille, extinction et surveillance de la batterie. Aucun type Arduino : le simulateur
// en fournit une version factice (sim/power_sim.cpp).
#include <stddef.h>
#include <stdint.h>

#include <atomic>

namespace power {

inline std::atomic<int> holds{0};

// Tant qu'un Hold existe, le processeur ne s'endort pas. Pour les tâches de fond
// (synchro, écriture SD, émission radio). Une app utilise plutôt App::busy().
class Hold {
 public:
  Hold() { holds++; }
  ~Hold() { holds--; }
  Hold(const Hold &) = delete;
  Hold &operator=(const Hold &) = delete;
};

struct Stats {
  uint32_t asleepS = 0;  // depuis le démarrage
  uint32_t uptimeS = 0;
  uint32_t touch = 0, radio = 0, button = 0, timer = 0;  // réveils
  const char *blocked = nullptr;  // raison pour laquelle la veille est coupée, sinon nullptr
};
Stats stats();

// Tension présente sur le port USB (ordinateur ou chargeur).
bool usbPresent();

// Réglages, conservés après extinction.
bool autoSleep();
void setAutoSleep(bool on);
int autoOffHours();  // 0 : jamais
void setAutoOffHours(int hours);
bool autoOffPaused();  // la radio mesh écoute : l'appareil doit rester joignable

// Non nul quand la carte doit s'éteindre d'elle-même : texte à afficher, éventuellement vide.
const char *shouldTurnOff();

// Images d'extinction intégrées (scripts/gen_off_image.py) : palette de 16 gris puis 540x960 demi-octets.
constexpr int kOffImages = 4;
constexpr size_t kOffImageSize = 64 + 540 / 2 * 960;
const uint8_t *offImage(int index);
int offImageChoice();
void setOffImageChoice(int index);

// Attend la fin des écritures et de la radio, puis coupe l'alimentation. Ne revient pas.
void off();
// Mêmes précautions, puis redémarre.
void restart();

// --- Appelés par main.cpp et hal.cpp seulement ---
// Tout début de setup() : carte éteinte par veille profonde, réveillée pour voir si l'USB est parti.
void resumeOff();
void begin();
// Fin de loop() : dort si rien ne l'interdit, sinon rend la main quelques millisecondes.
void idle(bool busy);
// Un bouton a été utilisé : même effet qu'un appui sur l'écran.
void activity();

}  // namespace power
