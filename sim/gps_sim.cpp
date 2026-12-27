// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gps_sim.h"

#include <math.h>

#include "gps_board.h"

GpsSim gpsSim;
static const char kFile[] = "/tracks/2026-12-25_1405.gpx";  // created with the first point

void GpsSim::pass(uint32_t seconds) {
  const bool searching = status.power == gps::Power::Starting || status.power == gps::Power::On;
  if (searching && !status.fix.valid) status.searchingS += seconds;
  if (!status.fix.valid && status.fixAgeS != UINT32_MAX) status.fixAgeS += seconds;
  status.nextPointS -= status.nextPointS < seconds ? status.nextPointS : seconds;
  if (status.track.state == gps::Recording::Active) status.track.durationS += seconds;
  if (utc) utc += seconds;
  revision++;
}

void GpsSim::locate(double latitude, double longitude, float altitudeM, float speedKmh, float courseDeg) {
  status.power = gps::Power::On;
  status.searchingS = status.fixAgeS = status.nextPointS = 0;
  status.fix = {true, latitude, longitude, true, altitudeM, speedKmh, speedKmh > 0, courseDeg, 0.9f};
  revision++;
}

void GpsSim::lose() {
  status.fix.valid = status.fix.hasCourse = false;
  status.fix.speedKmh = 0;
  status.satellitesUsed = 0;
  revision++;
}

void GpsSim::rest(uint32_t seconds) {
  lose();
  status.power = gps::Power::Resting;
  status.nextPointS = seconds;
  status.satellitesSeen = status.bestSignalDb = 0;
}

void GpsSim::walk(float eastM, float northM) {
  const gps::Point last = shape.empty() ? gps::Point{0, 0, true} : shape.back();
  if (shape.empty()) {
    shape.push_back(last);
    status.track.points++;
    startLatitude = status.fix.latitude;
    startLongitude = status.fix.longitude;
  }
  if (status.track.state != gps::Recording::Idle) status.track.file = kFile;
  shape.push_back({last.eastM + eastM, last.northM + northM, false});
  status.track.points++;
  status.track.distanceM = walkedM += hypotf(eastM, northM);
  revision++;
}

// --- service.h ------------------------------------------------------------------

namespace gps {

void turnOn() {
  if (gps_board::active) return gps_board::turnOn();
  gpsSim.calls++;
  if (gpsSim.status.power != Power::Off && gpsSim.status.power != Power::Resting) return;  // resting: tries at once
  gpsSim.status.power = Power::Starting;
  gpsSim.status.searchingS = 0;
  gpsSim.revision++;
}

void turnOff() {
  if (gps_board::active) return gps_board::turnOff();
  gpsSim.calls++;
  stop();
  Status &s = gpsSim.status;
  s.power = Power::Off;
  s.fix = {};
  s.fixAgeS = UINT32_MAX;
  s.satellitesUsed = s.satellitesSeen = s.bestSignalDb = 0;
  gpsSim.utc = 0;
  gpsSim.revision++;
}

bool powerShared() { return gps_board::active ? gps_board::powerShared() : gpsSim.shared; }
void setInterval(int minutes) {
  if (gps_board::active) return gps_board::setInterval(minutes);
  gpsSim.status.intervalMin = minutes;
  gpsSim.revision++;
}
uint32_t revision() { return gps_board::active ? gps_board::revision() : gpsSim.revision; }
Status status() { return gps_board::active ? gps_board::status() : gpsSim.status; }

std::vector<Point> shape(size_t max) {
  if (gps_board::active) return gps_board::shape(max);
  const std::vector<Point> &all = gpsSim.shape;
  if (all.size() <= max) return all;
  std::vector<Point> some;
  for (size_t i = 0; i < max; i++) some.push_back(all[i * (all.size() - 1) / (max - 1)]);
  return some;
}

bool trackStart(double *latitude, double *longitude) {
  if (gps_board::active) return gps_board::trackStart(latitude, longitude);
  *latitude = gpsSim.startLatitude;
  *longitude = gpsSim.startLongitude;
  return !gpsSim.shape.empty();
}

Result start() {
  if (gps_board::active) return gps_board::start();
  if (gpsSim.startResult != Result::Ok) return gpsSim.startResult;
  turnOn();
  Status &s = gpsSim.status;
  s.track = {};
  s.track.state = Recording::Active;
  s.missedPoints = 0;
  gpsSim.shape.clear();
  gpsSim.walkedM = 0;
  gpsSim.revision++;
  return Result::Ok;
}
void pause() {
  if (gps_board::active) return gps_board::pause();
  gpsSim.status.track.state = Recording::Paused;
  if (gpsSim.status.intervalMin) gpsSim.rest(0);
  gpsSim.revision++;
}
void resume() {
  if (gps_board::active) return gps_board::resume();
  gpsSim.status.track.state = Recording::Active;
  if (gpsSim.status.power == Power::Resting) turnOn();
  gpsSim.revision++;
}
void stop() {
  if (gps_board::active) return gps_board::stop();
  gpsSim.status.track.state = Recording::Idle;
  if (gpsSim.status.power == Power::Resting) gpsSim.status.power = Power::Off;
  gpsSim.revision++;
}

bool satelliteTime(time_t *utc) {
  if (gps_board::active) return gps_board::satelliteTime(utc);
  *utc = gpsSim.utc;
  return gpsSim.utc != 0;
}

void begin() {}
void update() {}
void flush() {}
uint32_t idleMs() { return UINT32_MAX; }

}  // namespace gps
