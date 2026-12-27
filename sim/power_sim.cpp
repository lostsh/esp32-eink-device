// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "power_sim.h"

#include <stdio.h>

#include "gps/service.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "sim.h"

PowerSim powerSim;

namespace power {
static bool sleepOn = true;
static int offHours = 0;

Stats stats() {
  Stats s;
  s.asleepS = 3480;
  s.uptimeS = 3600;
  s.touch = 128;
  s.radio = 1204;
  s.button = 17;
  s.blocked = powerSim.usb ? "paused, USB plugged in" : sleepOn ? nullptr : "off";
  return s;
}
bool usbPresent() { return powerSim.usb; }
bool unstable() { return powerSim.unstable; }
bool autoSleep() { return sleepOn; }
void setAutoSleep(bool on) { sleepOn = on; }
bool maySleepAlone() { return powerSim.sleepsAlone; }
int autoOffHours() { return offHours; }
void setAutoOffHours(int hours) { offHours = hours; }
const char *autoOffPaused() {
  return powerSim.meshListening ? "radio" : gps::status().track.state != gps::Recording::Idle ? "GPS" : nullptr;
}
const char *shouldTurnOff() {
  const char *note = powerSim.mustTurnOff;
  powerSim.mustTurnOff = nullptr;
  return note;
}
const uint8_t *offImage(int index) {
  static uint8_t images[kOffImages][kOffImageSize];
  static bool loaded[kOffImages];
  if (!loaded[index]) {
    char path[32];
    snprintf(path, sizeof path, "data/off_%d.bin", index);
    if (FILE *f = fopen(path, "rb")) {
      loaded[index] = fread(images[index], 1, kOffImageSize, f) == kOffImageSize;
      fclose(f);
    }
  }
  return images[index];
}
static int offChoice = 0;
int offImageChoice() { return offChoice; }
void setOffImageChoice(int index) { offChoice = index; }
void off() {
  powerSim.offCalls++;
  powerSim.refreshesAtOff = refreshes;
  if (powerSim.capture) save(powerSim.capture);
}
}  // namespace power

namespace hal {
bool homeHeld() {
  const bool held = powerSim.homeHeld;
  powerSim.homeHeld = false;
  return held;
}
bool sleepTouch() { return powerSim.touchAsleep = true; }
void wakeTouch() { powerSim.touchAsleep = false; }
}  // namespace hal

namespace rtc {
bool now(tm *local) {
  *local = powerSim.clock;
  return powerSim.clockValid;
}
bool set(tm local) {
  powerSim.clock = local;
  return powerSim.clockValid = true;
}
bool setUtc(time_t utc) {
  localtime_r(&utc, &powerSim.clock);
  return powerSim.clockValid = true;
}
}  // namespace rtc
