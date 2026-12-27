// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Sleep, power-off and battery monitoring. No Arduino type: the simulator
// provides a fake version (sim/power_sim.cpp).
#include <stddef.h>
#include <stdint.h>

#include <atomic>

namespace power {

inline std::atomic<int> holds{0};

// While a Hold exists, the CPU does not sleep. For background tasks
// (sync, SD write, radio transmission). An app uses App::busy() instead.
class Hold {
 public:
  Hold() { holds++; }
  ~Hold() { holds--; }
  Hold(const Hold &) = delete;
  Hold &operator=(const Hold &) = delete;
};

struct Stats {
  uint32_t asleepS = 0;  // since boot
  uint32_t uptimeS = 0;
  uint32_t touch = 0, radio = 0, button = 0, timer = 0;  // wake-ups
  const char *blocked = nullptr;                         // reason why sleep is disabled, otherwise nullptr
};
Stats stats();

// Voltage present on the USB port (computer or charger).
bool usbPresent();

// Settings, kept across power-off.
bool autoSleep();
void setAutoSleep(bool on);
// The device may show the sleep screen by itself: auto sleep on, nothing running in the background, no USB.
bool maySleepAlone();
int autoOffHours();  // 0: never
void setAutoOffHours(int hours);
const char *autoOffPaused();  // what keeps the device on ("radio", "GPS"), otherwise nullptr

// Non-null when the board must power itself off: text to show, possibly empty.
const char *shouldTurnOff();

// Built-in power-off images (scripts/gen_off_image.py): palette of 16 grays, then 540x960 nibbles.
constexpr int kOffImages = 4;
constexpr size_t kOffImageSize = 64 + 540 / 2 * 960;
const uint8_t *offImage(int index);
int offImageChoice();
void setOffImageChoice(int index);

// Waits for writes and the radio to finish, then cuts the power. Does not return.
void off();
// Same precautions, then restarts.
void restart();

// True after several restarts in a row that nobody asked for: what is read at every boot may be the cause.
bool unstable();

// --- Called by main.cpp and hal.cpp only ---
// Very start of setup(): board powered off through deep sleep, woken to see whether USB is gone.
void resumeOff();
void begin();
// End of loop(): sleeps if nothing forbids it, otherwise yields for a few milliseconds.
void idle(bool busy);
// A button was used: same effect as touching the screen.
void activity();

}  // namespace power
