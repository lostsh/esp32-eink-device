// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// GPS as seen by the apps. On the board: src/hal/gps_service.cpp, which feeds an Engine (engine.h)
// from the serial port; on PC: sim/gps_sim.cpp. Everything runs in loop(), without a task.
#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

namespace gps {

enum class Power : uint8_t {
  Off,
  Starting,  // powered, no valid sentence yet
  On,        // the module talks; see Fix::valid for the position
  Missing,   // powered but silent
  Resting,   // long hike: off until the next point
};

struct Fix {
  bool valid = false;                  // a position younger than a few seconds
  double latitude = 0, longitude = 0;  // WGS84 degrees
  bool hasAltitude = false;            // 3D fix
  float altitudeM = 0;                 // above mean sea level
  float speedKmh = 0;                  // 0 when standing still, position noise removed
  bool hasCourse = false;              // only known while moving: there is no compass
  float courseDeg = 0;                 // 0 = north, clockwise
  float hdop = 0;                      // 0 if unknown
};

enum class Recording : uint8_t { Idle, Active, Paused };

struct Track {
  Recording state = Recording::Idle;
  std::string file;             // "/tracks/2026-12-25_1405.gpx"; kept after stop(), empty if there was none since boot
  const char *error = nullptr;  // recording in trouble (SD card removed or full), or see notResumed()
  uint32_t points = 0;
  uint32_t distanceM = 0;
  uint32_t ascentM = 0, descentM = 0;
  uint32_t durationS = 0;  // pauses excluded
  uint32_t movingS = 0;

  // After a restart, the recording could not go on. `error` says why; `file` has what was recorded before.
  bool notResumed() const { return state == Recording::Idle && error && !points; }
};

struct Point {
  float eastM, northM;  // relative to the start of the track
  bool gap;             // first point after a pause: not linked to the previous one
};

struct Status {
  Power power = Power::Off;
  int satellitesUsed = 0, satellitesSeen = 0;
  int bestSignalDb = 0;           // strongest C/N0, 0 if nothing is heard
  uint32_t searchingS = 0;        // since power-on or since the position was lost, 0 with a valid fix
  Fix fix;                        // last known position, even when !fix.valid
  uint32_t fixAgeS = UINT32_MAX;  // UINT32_MAX: no position since turnOn()
  int intervalMin = 0;            // see setInterval()
  uint32_t nextPointS = 0;        // when Resting: time until the next attempt
  uint32_t missedPoints = 0;      // attempts given up without a position, in this track
  Track track;
};

enum class Result : uint8_t { Ok, NoCard };

// The GPS is off at boot. Turning it on or off never restarts the board. It shares the radio's power
// supply: with the radio on, the module stays powered (no battery saved), see powerShared().
void turnOn();
void turnOff();  // stops the recording first
bool powerShared();

// Long hike: while recording, the GPS only turns on every `minutes` to save one point, then turns off
// and the board sleeps. 0: continuous. Remembered across power-off; can change during a recording.
// Without a recording the GPS stays on. No battery is saved if powerShared().
void setInterval(int minutes);
constexpr int kIntervals[] = {0, 2, 5, 10, 30};

uint32_t revision();  // changes at most once per second, whenever status() changes
Status status();
// Shape of the current or last track, simplified to at most `max` points.
std::vector<Point> shape(size_t max);
// Where shape() starts. False if the track has no point yet.
bool trackStart(double *latitude, double *longitude);

// Recording turns the GPS on if needed, and starts even without a position: the first point waits for one.
Result start();
void pause();
void resume();
void stop();

// Satellite time, UTC, advanced to the present. False until it is reliable.
bool satelliteTime(time_t *utc);

// --- Called by main.cpp and power.cpp only ---
void begin();
void update();      // in loop(): serial port, engine, file
void flush();       // right before a restart: writes everything; the recording goes on after it
uint32_t idleMs();  // time until update() is needed again: 0 busy, UINT32_MAX when off

const char *describe(Result result);

}  // namespace gps
