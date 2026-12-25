#include "power_sim.h"

#include <stdio.h>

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
  s.blocked = powerSim.usb ? "en pause, USB branché" : sleepOn ? nullptr : "coupée";
  return s;
}
bool usbPresent() { return powerSim.usb; }
bool autoSleep() { return sleepOn; }
void setAutoSleep(bool on) { sleepOn = on; }
int autoOffHours() { return offHours; }
void setAutoOffHours(int hours) { offHours = hours; }
bool autoOffPaused() { return powerSim.meshListening; }
const char *shouldTurnOff() {
  const char *note = powerSim.mustTurnOff;
  powerSim.mustTurnOff = nullptr;
  return note;
}
const uint8_t *offImage() {
  static uint8_t image[kOffImageSize];
  static bool loaded = false;
  if (!loaded) {
    if (FILE *f = fopen("data/power_off.bin", "rb")) {
      loaded = fread(image, 1, sizeof image, f) == sizeof image;
      fclose(f);
    }
  }
  return image;
}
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
}  // namespace hal

namespace rtc {
bool now(tm *local) {
  *local = powerSim.clock;
  return powerSim.clockValid;
}
}  // namespace rtc
