// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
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

// Witness app: its save must come before the power-off image.
class Witness : public App {
 public:
  void onInit(lv_obj_t *) override {}
  void onExit() override {
    exits++;
    refreshesAtExit = refreshes;
  }
};
static const AppInfo witness = {"Witness", nullptr, []() -> App * { return new Witness; }, true};

// What the panel showed when the power was cut.
static std::vector<uint8_t> captured() {
  std::vector<uint8_t> px(540 * 960);
  const std::string path = std::string("sim/out/") + powerSim.capture + ".pgm";
  FILE *f = fopen(path.c_str(), "rb");
  if (!f || fseek(f, -static_cast<long>(px.size()), SEEK_END) != 0 || fread(px.data(), 1, px.size(), f) != px.size())
    px.clear();
  if (f) fclose(f);
  return px;
}

// Compares with the expected levels, within one gray (LVGL works in RGB565).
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
  const auto put = [&](int at, uint32_t v) {
    for (int i = 0; i < 4; i++) s[at + i] = v >> (8 * i);
  };
  s[0] = 'B';
  s[1] = 'M';
  put(10, 54);
  put(14, 40);
  put(18, 540);
  put(22, height);
  s[26] = 1;
  s[28] = 24;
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
  storage::remove("/poweroff.bmp");
  homeFlag = true;
  run(200);

  // --- Time in the bar ---
  check(!shows("14:05"), "time unknown: nothing in the bar");
  powerSim.clockValid = true;
  powerSim.clock.tm_year = 126;
  powerSim.clock.tm_mon = 11;
  powerSim.clock.tm_mday = 25;
  powerSim.clock.tm_hour = 14;
  powerSim.clock.tm_min = 5;
  tap(270, 878);
  check(shows("14:05") && shows("25 Dec 2026"), "the time shows when an app opens");
  save("power-1-settings");
  powerSim.clock.tm_min = 6;
  int before = refreshes;
  run(20000);
  check(refreshes == before && shows("14:05"), "a passing minute redraws nothing");
  tap(400, 634);
  check(refreshes == before + 1 && shows("14:06") && shows("Auto sleep: off"),
        "the time follows the refresh of a press");
  tap(400, 634);
  check(shows("Auto sleep: on"), "sleep can be enabled again");
  const char *const kSteps[] = {"2 h", "8 h", "24 h", "never"};
  bool steps = true;
  for (const char *text : kSteps) {
    tap(140, 722);
    steps &= shows((std::string("Auto off: ") + text).c_str());
  }
  check(steps, "auto off cycles through its values");
  powerSim.meshListening = true;
  tap(140, 722);
  check(shows("Auto off: 2 h") && shows("paused (radio)"), "mesh radio listening: auto off is shown as paused");
  save("power-1-settings-radio");
  for (int i = 0; i < 3; i++) tap(140, 722);
  powerSim.meshListening = false;
  tap(140, 810);
  save("power-11-radio");
  check(shows("Turn off the radio?") && hal::radioWanted(), "radio: nothing changes without confirmation");
  for (int y = 500; y < 660; y += 40) tap(270, y, 50, 50);
  check(shows("Turn off the radio?") && !shows("Restarting…"), "radio: a double tap on the way here restarts nothing");
  app_manager::open(apps::radioPower);
  run(2000);
  before = refreshes;
  for (int y = 500; y < 760 && !shows("Restarting…"); y += 40) tap(270, y);
  check(shows("Restarting…") && hal::radioWanted(), "radio: the restart is announced first");
  run(1200);
  check(!hal::radioWanted(), "radio: off after confirmation");
  app_manager::open(apps::settings);
  run(200);
  check(shows("Radio: off…"), "radio: the state shows in the settings");
  save("power-12-radio-off");
  tap(140, 810);
  save("power-13-radio-on");
  hal::setRadio(true);
  app_manager::open(apps::settings);
  run(200);
  // Manual setting. Rows of 100 px starting at 108; "-" around x = 256, "+" around x = 466.
  const tm kept = powerSim.clock;
  powerSim.clockValid = false;
  tap(140, 898);
  check(!shows("Set clock") && shows("2026") && shows("Save"), "clock setting: starting date when the time is unknown");
  tap(256, 150);
  check(shows("31"), "clock setting: the day before January 1 is the 31st");
  before = refreshes;
  tap(466, 250);
  check(shows("28") && refreshes == before + 1, "clock setting: the 31st becomes the 28th in February, in one refresh");
  tap(466, 550, 700);
  tap(256, 550);
  tap(256, 450);
  save("power-10-clock");
  tap(270, 786);
  check(shows("28 Feb 2026") && powerSim.clock.tm_hour == 11 && powerSim.clock.tm_min == 9,
        "clock setting: saved, back to the settings");
  powerSim.clock = kept;
  homeFlag = true;
  run(200);
  before = refreshes;
  powerSim.clock.tm_min = 30;
  run(3600000);
  check(refreshes == before + 1 && !shows("14:"),
        "an hour without a touch: the time disappears once, then nothing more");
  tap(270, 878);
  run(400000);
  before = refreshes;
  homeFlag = true;
  run(10000);
  check(refreshes == before + 1 && shows("14:30"), "home button after a long pause: a single refresh");
  tap(270, 878);

  // --- Confirmation ---
  tap(400, 898);
  check(shows("Turn off the device") && shows("PWR") && powerSim.offCalls == 0, "\"Power off\" asks for confirmation");
  save("power-2-confirmation");
  homeFlag = true;
  run(200);
  powerSim.usb = true;
  powerSim.homeHeld = true;
  run(200);
  check(shows("USB is plugged in"), "long press: confirmation, explaining the USB case");
  save("power-3-confirmation-usb");
  powerSim.usb = false;

  // --- Power-off ---
  turnOff("power-4-off");
  check(exits == 1 && powerSim.offCalls == 1, "power-off: the app is closed, then the power is cut");
  check(refreshesAtExit < powerSim.refreshesAtOff, "the save precedes the image, the image precedes the cut");
  check(matches(captured(), builtin), "the built-in image covers the whole screen");
  run(200);

  tap(270, 878);
  tap(400, 810);
  check(shows("Shown while"), "the image selection screen opens");
  save("power-8-choice");
  before = refreshes;
  tap(400, 650);
  check(power::offImageChoice() == 3 && refreshes == before + 1, "tapping an image selects it, in one refresh");
  save("power-8-choice-changed");
  for (int i = 1; i < power::kOffImages; i++) {
    power::setOffImageChoice(i);
    turnOff("power-9-image");
    check(matches(captured(), builtin), "the selected image is the one shown");
    run(200);
  }
  power::setOffImageChoice(0);

  storage::write("/poweroff.bmp", bmp(960));
  turnOff("power-5-bmp");
  check(matches(captured(), gradient), "poweroff.bmp from the SD card, right way up");
  run(200);
  storage::write("/poweroff.bmp", bmp(-960));
  turnOff("power-5-bmp");
  check(matches(captured(), gradient), "poweroff.bmp saved top to bottom");
  run(200);
  bool safe = true;
  std::string bad = bmp(960);
  for (const std::string &data : {bad.substr(0, 20), bad.substr(0, 200000), std::string(3000, 'x'),
                                  std::string("BM") + std::string(60, '\xFF')}) {
    storage::write("/poweroff.bmp", data);
    turnOff("power-6-invalid");
    safe &= matches(captured(), builtin);
    run(200);
  }
  check(safe, "invalid or truncated poweroff.bmp: built-in image");
  storage::remove("/poweroff.bmp");

  powerSim.mustTurnOff = "Battery empty: plug in USB";
  powerSim.capture = "power-7-battery";
  const int calls = powerSim.offCalls;
  app_manager::update();
  const std::vector<uint8_t> empty = captured();
  check(powerSim.offCalls == calls + 1 && matches(empty, builtin, 896) && !matches(empty, builtin),
        "battery empty: power-off with a message");
  powerSim.capture = nullptr;
  run(200);

  const auto cycle = [] {
    tap(270, 878);
    tap(400, 810);
    homeFlag = true;
    run(100);
    tap(270, 878);
    tap(400, 898);
    tap(270, 560);
    turnOff(nullptr);
    run(100);
  };
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 50; i++) cycle();
  check(liveBlocks == blocks, "no block lost after 50 settings and power-offs");
  powerSim.clockValid = false;
  homeFlag = true;
  run(200);
}
