// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Hike in progress: the chosen map and route, and what is left to walk. Survives the closing of the app, and a
// restart. No hardware here: it reads gps::status() and the SD card, the same on the board and on PC.
#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

namespace hike {

enum class State : uint8_t { None, Loading, Ready, Failed };

struct Guide {
  State route = State::None;
  const char *error = nullptr;  // Failed: why, in words for the user
  std::string file, name;       // "/routes/lake.gpx", "Tour of the lake"
  bool reversed = false;
  uint32_t totalM = 0, totalAscentM = 0;
  bool hasAltitudes = false;  // otherwise no ascent
  bool loop = false;          // the end of the route is its start

  // A position was received since follow(), or since the restart: the fields below are valid. They stay as they
  // are when the GPS is off or lost: see `positionAt`, or the age in gps::status().
  bool placed = false;
  time_t positionAt = 0;   // UTC, 0 if the time was unknown
  bool joined = false;     // on the route, now or before; until then `off` only means "not there yet"
  bool off = false;        // left the route (more than kOffM, for good)
  uint32_t offM = 0;       // distance to the route
  float backDeg = 0;       // direction of the closest point of the route, 0 = north
  bool backwards = false;  // walking the route from its end to its start for a while: propose reverse()
  bool arrived = false;
  // Along the route, from its start and to its end, wherever it was joined. Off the route: where it was left.
  uint32_t doneM = 0, leftM = 0, ascentLeftM = 0;

  // UTC, for localtime(). 0 if unknown: no clock, no position, or not joined yet (arrival and turnBack).
  // Rounded to 5 minutes, except the sunset.
  time_t arrival = 0;  // at the end of the route, at the pace so far, without further breaks
  time_t sunset = 0;   // today, at this place, flat horizon; 0 also when the sun does not set or rise
  // Latest time to turn around, walking on until then, to be back where the walk began `marginMin` before sunset, by
  // the way walked so far. In the past: too late, turn around now. The walk began with the recording, or with follow().
  // On a loop, going on also leads to the start: 0 when it does so in time, and as soon as it is the shortest way.
  time_t turnBack = 0;
};

constexpr int kOffM = 50;
constexpr int kMargins[] = {0, 30, 60, 90, 120};  // minutes before sunset

struct LinePoint {
  double latitude, longitude;
  bool gap;         // not linked to the previous one
  float atM;        // distance from the start of the route
  float altitudeM;  // without its noise; 0 without altitudes
  float ascentM;    // since the start of the route
};

uint32_t revision();  // changes whenever guide() changes, at most once per second
Guide guide();
// The route, simplified (3 m at most for a usual one), in walking order. Empty unless Ready.
// The reference is valid until the next follow(), reverse(), stopFollowing() or update().
const std::vector<LinePoint> &line();

void follow(const std::string &file);  // of /routes or /tracks; loaded in the background, by update()
void reverse();
void stopFollowing();
std::string mapFile();  // chosen map, empty if none
void setMap(const std::string &file);
int marginMin();
void setMargin(int minutes);

// --- Called by main.cpp only ---
void begin();
void update(uint32_t nowMs);  // in loop(); short steps
bool busy();                  // loading: the board must not sleep

}  // namespace hike
