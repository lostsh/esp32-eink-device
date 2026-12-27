// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The real src/hal/gps_service.cpp on PC, with a simulated L76K on its serial port.
#include "gps/service.h"
#include "gps_module.h"

struct GpsBoard {
  Module module{kOpen};
  Walker walker;
  int64_t utc = kChristmas;  // true time
  bool sky = true;           // satellites in view
  bool mute = false;
  int coldS = 30;         // from power-on to the first position
  uint32_t poweredS = 0;  // total time with the supply on

  void begin();                           // boot; from now on gps::* is the real service
  void end();                             // back to the fake one
  void reboot(int seconds, bool wanted);  // settings and files are kept; unwanted: a crash
  void second();                          // time goes by, by one second; lv_tick must follow
};
extern GpsBoard gpsBoard;

namespace gps_board {
extern bool active;
void begin();
void update();
void turnOn();
void turnOff();
bool powerShared();
void setInterval(int minutes);
uint32_t revision();
gps::Status status();
std::vector<gps::Point> shape(size_t max);
bool trackStart(double *latitude, double *longitude);
gps::Result start();
void pause();
void resume();
void stop();
bool satelliteTime(time_t *utc);
void flush();
uint32_t idleMs();
}  // namespace gps_board
