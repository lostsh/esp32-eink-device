// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Hardware interface seen by the apps. No Arduino type here: the simulator
// (sim/) provides a second implementation.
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
  const char *touch = nullptr;  // name of the detected controller, nullptr if none
  uint32_t sdSizeMb = 0;
  uint32_t sdStarts = 0;  // the files opened before the last one no longer exist
};

struct Battery {
  bool valid = false;
  int percent = 0;
  int millivolts = 0;
  int milliamps = 0;  // positive when charging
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

// Initializes all the hardware, including the display and LVGL input.
void begin();
const Status &status();
bool mountSd();  // true if the card answers, or answers again; blocks for more than a second if there is none

Battery battery();
RadioStats radioStats();
// The change is saved, then the device restarts. The GPS (gps/service.h) shares the radio's power supply.
bool radioWanted();
void setRadio(bool on);

// Writes then reads back a file on the SD card while the radio is kept busy.
bool startBusTest();
BusTest busTest();

int backlight();  // 0 (off) to 3
void setBacklight(int level);
void pauseBacklight(bool paused);  // the level is kept

// The next refresh cleanly replaces one screen with another.
void requestQualityRefresh();
// The next refresh fully clears the panel (removes ghosting).
void requestCleanRefresh();

// True once per press of the "home" touch key.
bool homePressed();
// True once per short press of the side button.
bool sidePressed();
// True once when the side button is held: 1.5 s, or 1 s with the touch screen asleep.
bool homeHeld();

// Touch screen asleep, to save battery: only the side button answers. False if the panel cannot do it.
bool sleepTouch();
void wakeTouch();

uint32_t freeHeap();
uint32_t freePsram();

}  // namespace hal
