#include <stdio.h>
#include <sys/stat.h>

#include <string>
#include <vector>

#include "apps/apps.h"
#include "core/app_manager.h"
#include "hal/hal.h"
#include "hal/storage.h"
#include "power_sim.h"
#include "sim.h"

static int exits = 0, refreshesAtExit = 0;

// App témoin : sa sauvegarde doit précéder l'image d'extinction.
class Witness : public App {
 public:
  void onInit(lv_obj_t *) override {}
  void onExit() override {
    exits++;
    refreshesAtExit = refreshes;
  }
};
static const AppInfo witness = {"Témoin", nullptr, []() -> App * { return new Witness; }, true};

// Ce que la dalle montrait à la coupure.
static std::vector<uint8_t> captured() {
  std::vector<uint8_t> px(540 * 960);
  const std::string path = std::string("sim/out/") + powerSim.capture + ".pgm";
  FILE *f = fopen(path.c_str(), "rb");
  if (!f || fseek(f, -static_cast<long>(px.size()), SEEK_END) != 0 || fread(px.data(), 1, px.size(), f) != px.size()) px.clear();
  if (f) fclose(f);
  return px;
}

// Compare aux niveaux attendus, à un gris près (LVGL travaille en RGB565).
static bool matches(const std::vector<uint8_t> &px, int (*level)(int x, int y), int rows = 960) {
  if (px.empty()) return false;
  for (int y = 0; y < rows; y++)
    for (int x = 0; x < 540; x++)
      if (abs(px[y * 540 + x] / 16 - level(x, y)) > 1) return false;
  return true;
}

static int builtin(int x, int y) {
  const uint8_t b = power::offImage(power::offImageChoice())[64 + y * 270 + x / 2];
  return x & 1 ? b & 15 : b >> 4;
}
static int gradient(int x, int y) { return (x / 34 + y / 60) % 16; }

static std::string bmp(int height) {
  std::string s(54, '\0');
  const auto put = [&](int at, uint32_t v) { for (int i = 0; i < 4; i++) s[at + i] = v >> (8 * i); };
  s[0] = 'B'; s[1] = 'M';
  put(10, 54); put(14, 40); put(18, 540); put(22, height); s[26] = 1; s[28] = 24;
  for (int i = 0; i < 960; i++)
    for (int x = 0; x < 540; x++) s.append(3, static_cast<char>(gradient(x, height > 0 ? 959 - i : i) * 17));
  return s;
}

static void turnOff(const char *name) {
  powerSim.capture = name;
  app_manager::open(witness);
  run(100);
  app_manager::shutdown();
  app_manager::update();
}

void testPower() {
  mkdir("sim/sd", 0755);
  storage::remove("/extinction.bmp");
  homeFlag = true;
  run(200);

  // --- Heure dans la barre ---
  check(!shows("14:05"), "heure inconnue : rien dans la barre");
  powerSim.clockValid = true;
  powerSim.clock.tm_year = 126; powerSim.clock.tm_mon = 11; powerSim.clock.tm_mday = 25;
  powerSim.clock.tm_hour = 14; powerSim.clock.tm_min = 5;
  tap(400, 700);
  check(shows("14:05") && shows("25/12/2026"), "l'heure s'affiche à l'ouverture d'une app");
  save("power-1-reglages");
  powerSim.clock.tm_min = 6;
  int before = refreshes;
  run(20000);
  check(refreshes == before && shows("14:05"), "une minute qui passe ne redessine rien");
  tap(400, 634);
  check(refreshes == before + 1 && shows("14:06") && shows("Veille auto : non"), "l'heure suit le rafraîchissement d'un appui");
  tap(400, 634);
  check(shows("Veille auto : oui"), "la veille se réactive");
  const char *const kSteps[] = {"2 h", "8 h", "24 h", "jamais"};
  bool steps = true;
  for (const char *text : kSteps) {
    tap(140, 722);
    steps &= shows((std::string("Arrêt auto : ") + text).c_str());
  }
  check(steps, "l'arrêt automatique parcourt ses valeurs");
  powerSim.meshListening = true;
  tap(140, 722);
  check(shows("Arrêt auto : 2 h") && shows("en pause (radio)"), "radio mesh à l'écoute : l'arrêt automatique est annoncé en pause");
  save("power-1-reglages-radio");
  for (int i = 0; i < 3; i++) tap(140, 722);
  powerSim.meshListening = false;
  tap(140, 810);
  save("power-11-radio");
  check(shows("Couper la radio et le GPS ?") && hal::radioWanted(), "radio : rien ne change sans confirmation");
  before = refreshes;
  for (int y = 500; y < 760 && !shows("Redémarrage…"); y += 40) tap(270, y);
  check(shows("Redémarrage…") && hal::radioWanted(), "radio : le redémarrage est annoncé d'abord");
  run(1200);
  check(!hal::radioWanted(), "radio : coupée après confirmation");
  app_manager::open(apps::settings);
  run(200);
  check(shows("Radio : coupée…"), "radio : l'état se voit dans les réglages");
  save("power-12-radio-coupee");
  tap(140, 810);
  save("power-13-radio-allumer");
  hal::setRadio(true);
  app_manager::open(apps::settings);
  run(200);
  // Réglage à la main. Lignes de 100 px à partir de 108 ; « - » vers x = 256, « + » vers x = 466.
  const tm kept = powerSim.clock;
  powerSim.clockValid = false;
  tap(140, 898);
  check(shows("Régler") == false && shows("2026") && shows("Enregistrer"), "réglage de l'heure : date de départ sans heure connue");
  tap(256, 150);
  check(shows("31"), "réglage de l'heure : la veille du 1er janvier est le 31");
  before = refreshes;
  tap(466, 250);
  check(shows("28") && refreshes == before + 1, "réglage de l'heure : le 31 devient le 28 en février, en un rafraîchissement");
  tap(466, 550, 700);
  tap(256, 550);
  tap(256, 450);
  save("power-10-heure");
  tap(270, 786);
  check(shows("28/02/2026") && powerSim.clock.tm_hour == 11 && powerSim.clock.tm_min == 9, "réglage de l'heure : enregistré, retour aux réglages");
  powerSim.clock = kept;
  homeFlag = true;
  run(200);
  before = refreshes;
  powerSim.clock.tm_min = 30;
  run(3600000);
  check(refreshes == before + 1 && !shows("14:"), "une heure sans toucher : l'heure s'efface une fois, puis plus rien");
  tap(400, 700);
  run(400000);
  before = refreshes;
  homeFlag = true;
  run(10000);
  check(refreshes == before + 1 && shows("14:30"), "bouton home après une longue pause : un seul rafraîchissement");
  tap(400, 700);

  // --- Confirmation ---
  tap(400, 898);
  check(shows("Éteindre l'appareil") && shows("PWR") && powerSim.offCalls == 0, "« Éteindre » demande une confirmation");
  save("power-2-confirmation");
  homeFlag = true;
  run(200);
  powerSim.usb = true;
  powerSim.homeHeld = true;
  run(200);
  check(shows("USB branché"), "appui long : confirmation, avec l'explication du mode USB");
  save("power-3-confirmation-usb");
  powerSim.usb = false;

  // --- Extinction ---
  turnOff("power-4-extinction");
  check(exits == 1 && powerSim.offCalls == 1, "extinction : l'app est fermée, puis l'alimentation coupée");
  check(refreshesAtExit < powerSim.refreshesAtOff, "la sauvegarde précède l'image, l'image précède la coupure");
  check(matches(captured(), builtin), "l'image intégrée couvre tout l'écran");
  run(200);

  tap(400, 700);
  tap(400, 810);
  check(shows("Affichée quand"), "l'écran de choix de l'image s'ouvre");
  save("power-8-choix");
  before = refreshes;
  tap(400, 650);
  check(power::offImageChoice() == 3 && refreshes == before + 1, "toucher une image la choisit, en un rafraîchissement");
  save("power-8-choix-change");
  for (int i = 1; i < power::kOffImages; i++) {
    power::setOffImageChoice(i);
    turnOff("power-9-image");
    check(matches(captured(), builtin), "l'image choisie est celle qui s'affiche");
    run(200);
  }
  power::setOffImageChoice(0);

  storage::write("/extinction.bmp", bmp(960));
  turnOff("power-5-bmp");
  check(matches(captured(), gradient), "extinction.bmp de la carte SD, à l'endroit");
  run(200);
  storage::write("/extinction.bmp", bmp(-960));
  turnOff("power-5-bmp");
  check(matches(captured(), gradient), "extinction.bmp enregistré de haut en bas");
  run(200);
  bool safe = true;
  std::string bad = bmp(960);
  for (const std::string &data : {bad.substr(0, 20), bad.substr(0, 200000), std::string(3000, 'x'), std::string("BM") + std::string(60, '\xFF')}) {
    storage::write("/extinction.bmp", data);
    turnOff("power-6-invalide");
    safe &= matches(captured(), builtin);
    run(200);
  }
  check(safe, "extinction.bmp invalide ou tronqué : image intégrée");
  storage::remove("/extinction.bmp");

  powerSim.mustTurnOff = "Batterie vide : brancher l'USB";
  powerSim.capture = "power-7-batterie";
  const int calls = powerSim.offCalls;
  app_manager::update();
  const std::vector<uint8_t> empty = captured();
  check(powerSim.offCalls == calls + 1 && matches(empty, builtin, 896) && !matches(empty, builtin),
        "batterie vide : extinction avec un message");
  powerSim.capture = nullptr;
  run(200);

  const auto cycle = [] {
    tap(400, 700);
    tap(400, 810);
    homeFlag = true;
    run(100);
    tap(400, 700);
    tap(400, 898);
    tap(270, 560);
    turnOff(nullptr);
    run(100);
  };
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 50; i++) cycle();
  check(liveBlocks == blocks, "aucun bloc perdu après 50 réglages et extinctions");
  powerSim.clockValid = false;
  homeFlag = true;
  run(200);
}
