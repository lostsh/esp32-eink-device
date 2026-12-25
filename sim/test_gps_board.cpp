// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Whole days of hiking: the GPS app above the real service and the real engine, with simulated sentences.
#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

#include "apps/apps.h"
#include "core/app_manager.h"
#include "gps_board.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "mesh/service.h"
#include "power_sim.h"
#include "sim.h"
#include "storage_sim.h"

using gps::Power;
using gps::Recording;

namespace {

constexpr int kLast = 822, kAbove = 730, kFoot = 906, kFootAbove = 814, kFootHigh = 722, kLeft = 140, kRight = 400,
              kChoice = 222;
constexpr int kStep = 200;

int clockError = 0;

void setClock() {
  const time_t t = gpsBoard.utc + clockError;
  localtime_r(&t, &powerSim.clock);
}
void pass(int seconds, double kmh = 0, double heading = 0) {
  Walker &w = gpsBoard.walker;
  while (seconds--) {
    w.speed = kmh / 3.6;
    w.heading = heading * M_PI / 180;
    w.east += w.speed * sin(w.heading);
    w.north += w.speed * cos(w.heading);
    gpsBoard.second();
    setClock();
    for (int t = 0; t < 1000; t += kStep) {
      lv_tick_inc(kStep);
      gps_board::update();
      app_manager::update();
    }
  }
}
// After a minute without a touch, a long hike puts the touch screen to sleep.
void press(int x, int y) {
  if (powerSim.touchAsleep) {
    homeFlag = true;
    run(300);
  }
  tap(x, y);
  gps_board::update();
}
void open(const AppInfo &app) {
  app_manager::open(app);
  run(200);
}
void position() { press(90, 918); }
void track() { press(270, 918); }
void clock() { press(450, 918); }
void home() {
  app_manager::goHome();
  run(200);
}
Power power() { return gps::status().power; }

void testTurnOn() {
  open(apps::gps);
  press(270, kLast);
  check(shows("GPS is starting") && power() == Power::Starting, "gps board: turned on");
  clock();
  check(shows("a few seconds after the position"), "gps board: when the time comes");
  position();
  pass(35);
  check(shows("Position found") && shows("45.3"), "gps board: position after a cold start");
  clock();
  pass(12);
  check(shows("on time"), "gps board: then the time");
  position();
  press(270, kLast);
  gpsBoard.walker.north += 9000;
  pass(26 * 3600);
  press(270, kLast);
  pass(10);
  check(shows("Searching") && !shows("45.3") && !shows("Send my"),
        "gps board: the next day, yesterday's position is neither shown nor offered");
  press(270, kLast);
}

void testNothing() {
  gpsBoard.sky = false;
  track();
  press(270, kLast);
  check(shows("Recording") && shows("waiting for a position"), "gps board: recording started indoors");
  press(kRight, kLast);
  check(shows("No point has been recorded") && !shows("is saved"), "gps board: nothing to save, said before stopping");
  gpsShot("50-stop-nothing");
  press(270, kFootHigh);
  check(shows("Nothing was saved") && power() == Power::Off, "gps board: and after");
  gpsShot("51-nothing-saved");
  home();
  open(apps::gps);
}

void testContinuous() {
  gpsBoard.sky = false;
  track();
  press(270, kLast);
  home();
  pass(3600);
  check(shows("Recording 0.0 km"), "gps board: left indoors with the app closed");
  open(apps::gps);
  gpsBoard.sky = true;
  pass(1800, 4, 30);
  gpsBoard.sky = false;
  pass(300, 4, 30);
  press(270, 300);
  check(shows("waiting for a position"), "gps board: tunnel");
  gpsBoard.sky = true;
  pass(300, 4, 30);
  const uint32_t metres = gps::status().track.distanceM;
  check(abs(static_cast<int>(metres) - 2667) < 150, "gps board: tunnel crossed");

  press(kLeft, kLast);
  pass(1500, 4, 30);
  press(270, 300);
  check(shows("Paused") && shows("Start, from the pause") && !shows("Back to the start") &&
            gps::status().track.distanceM - metres < 10,
        "gps board: walking during a pause, the way back is not given as the current one");
  gpsShot("52-paused-walking");
  press(kLeft, kLast);
  pass(600, 4, 210);
  press(270, 300);
  check(shows("Back to the start"), "gps board: resumed");
}

void testLongHike() {
  press(270, kAbove);
  press(270, kChoice + 2 * 92);  // every 5 min, during the track
  pass(30, 4, 210);
  check(shows("next point at") && power() == Power::Resting, "gps board: long hike, resting after a point");
  clock();
  check(shows("During a long hike"), "gps board: long hike, why there is no satellite time");
  gpsShot("53-time-long-hike");
  track();
  press(kLeft, kLast);
  position();
  press(kLeft, kLast);
  pass(60);
  check(shows("Position found") && gps::status().track.state == Recording::Paused, "gps board: located during a pause");
  pass(120);
  check(shows("recording paused") && power() == Power::Resting, "gps board: and then back to rest");
  track();
  press(kLeft, kLast);
  const uint32_t before = gps::status().track.points, on = gpsBoard.poweredS;
  const int drawn = refreshes;
  pass(6 * 3600, 3.5, 300);  // past midnight
  const uint32_t points = gps::status().track.points - before;
  printf("       6 h, a point every 5 min: %u points, GPS on %u s, %d refreshes\n", points, gpsBoard.poweredS - on,
         refreshes - drawn);
  check(points >= 71 && points <= 73 && refreshes - drawn <= 80,
        "gps board: six hours untouched, one point and one refresh every 5 min");

  powerSim.clockValid = false;
  press(270, 300);
  pass(400);
  const int undated = refreshes;
  pass(3600, 3.5, 300);
  printf("       without a clock: %d refreshes in an hour\n", refreshes - undated);
  check(shows("a point within") && refreshes - undated <= 13, "gps board: without a clock, no refresh every minute");
  powerSim.clockValid = true;

  gpsBoard.sky = false;
  pass(13 * 3600);
  position();
  check(shows("Position received on 2"), "gps board: a position of the day before has its date");
  gpsShot("54-old-position");
  gpsBoard.mute = true;
  for (int i = 0; i < 3600 && power() != Power::Missing; i++) pass(1);
  home();
  check(shows("Not saving"), "gps board: silent module, said on the home screen");
  gpsBoard.mute = false;
  gpsBoard.sky = true;
  pass(1800);
  open(apps::gps);
}

void testCard() {
  storage::sim::failing = true;
  pass(1200, 4, 0);
  check(shows("nothing is being saved"), "gps board: card removed");
  open(apps::powerOff);
  check(shows("will be lost"), "gps board: card removed, what a power-off loses");
  gpsShot("55-power-off-no-card");
  open(apps::radioPower);
  check(shows("loses the end"), "gps board: and a restart");
  gpsShot("56-radio-no-card");
  open(apps::gps);
  press(kRight, kLast);
  press(270, power() == Power::Resting ? kFootAbove : kFootHigh);
  check(shows("may be missing") && power() == Power::Off, "gps board: stopped without a card");
  storage::sim::failing = false;
  pass(60);
  check(shows("Track saved") && !gps::status().track.error,
        "gps board: card back with the GPS off, the end is written");

  storage::sim::failing = true;
  press(270, kLast);
  check(shows("No SD card, or not formatted as FAT32"), "gps board: no card");
  gpsShot("57-no-card");
  storage::sim::failing = false;
  press(270, kLast);
  storage::sim::failing = true;
  pass(120);
  press(kRight, kLast);
  press(270, power() == Power::Resting ? kFootAbove : kFootHigh);
  check(shows("the track is not saved"), "gps board: card removed before the first point");
  gpsShot("58-not-saved");
  storage::sim::failing = false;
  pass(60);
  gps::setInterval(0);
}

// The radio is on, the clock is one hour late.
void testMessage() {
  hal::setRadio(true);
  messaging::setTransmit(true);
  clockError = -3600;
  open(apps::gps);
  position();
  press(270, kLast);
  pass(60, 4, 0);
  const time_t t = gpsBoard.utc;
  char expected[40];
  strftime(expected, sizeof expected, "(my position at %H:%M", localtime(&t));
  press(270, kAbove);
  press(200, 230);
  check(shows(expected), "gps board: message with the satellite time, the clock being wrong");
  press(270, kFoot);
  gpsBoard.sky = false;
  pass(7000);
  press(270, kAbove);
  press(200, 230);
  check(shows("(my last known position, over 1 h ago, at "), "gps board: an old position says its age in the message");
  gpsShot("59-old-message");
  press(270, kFoot);
  powerSim.clockValid = false;
  press(270, kAbove);
  press(200, 230);
  check(shows("over 1 h ago"), "gps board: also without a clock");
  press(270, kFoot);
  powerSim.clockValid = true;
  clockError = 0;
}

}  // namespace

void testGpsBoard() {
  setenv("TZ", rtc::kTimezone, 1);
  tzset();
  powerSim.clockValid = true;
  setClock();
  const bool radio = hal::radioWanted();
  hal::setRadio(false);
  gpsBoard.begin();
  testTurnOn();
  testNothing();
  testContinuous();
  testLongHike();
  testCard();
  testMessage();
  gpsBoard.end();
  home();
  hal::setRadio(radio);
  powerSim.clockValid = false;
}
