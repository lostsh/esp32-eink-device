// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// NMEA decoding, position filtering and GPX recording. No hardware: time is given by the caller,
// files go through hal/storage.h. Not thread-safe, everything is called from loop().
#include <stddef.h>

#include "service.h"

namespace gps {

class Engine {
 public:
  Engine();
  ~Engine();
  Engine(const Engine &) = delete;
  Engine &operator=(const Engine &) = delete;

  // Power changes, including between two points of a long hike: the track goes on. `on` requires a fresh
  // position and a fresh time; the last position stays readable in Status with its age.
  void powered(bool on, uint32_t nowMs);
  void setInterval(int minutes);  // 0: continuous
  // Interval mode, since powered(true): a position good enough was saved, the GPS can be turned off.
  bool pointSaved() const;
  void missed();                                             // the caller gave up on this point
  void feed(const char *data, size_t size, uint32_t nowMs);  // any split, garbage included
  void tick(uint32_t nowMs);  // ages, durations, periodic file writes; several times per second at most
  bool talking() const;       // a sentence with a valid checksum arrived since powered(true)
  uint32_t epochs() const;    // complete one-second bursts received since powered(true)

  uint32_t revision() const;
  Status status() const;  // `power` is filled in by the caller
  std::vector<Point> shape(size_t max) const;
  bool trackStart(double *latitude, double *longitude) const;

  Result start(uint32_t nowMs);
  // After a restart: goes on with the track of this file, active or paused. `offS`: how long the device was off,
  // negative if unknown. False if it cannot be continued, or if it was active and off for long.
  bool reopen(const std::string &path, bool paused, int64_t offS, uint32_t nowMs);
  const std::string &file() const;  // empty until the first point is written
  void pause(uint32_t nowMs);
  void resume(uint32_t nowMs);
  void stop(uint32_t nowMs);
  void flush();

  bool satelliteTime(uint32_t nowMs, time_t *utc) const;

 private:
  struct State;
  State *s_;
};

}  // namespace gps
