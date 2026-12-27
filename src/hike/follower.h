// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Where the walker is along the route. A place can belong to several parts of it (crossing, out and back, end of a
// loop): each is a guess with a cost, and the way they follow each other tells them apart.
#include <vector>

#include "route.h"

namespace hike {

struct Position {
  double latitude = 0, longitude = 0;
  float hdop = 0;  // 0 if unknown
  float speedKmh = 0;
  uint32_t atMs = 0;    // when it was received
  bool single = false;  // long hike: no other one before several minutes
};

class Follower {
 public:
  // `atM`: known progress, negative if there is none.
  void begin(const Route *route, float atM = -1, float fromM = 0);
  bool move(const Position &p);  // false if nothing changed

  bool joined() const { return joined_; }
  bool off() const { return off_ && !arrived_; }
  float offM() const { return offM_; }
  float backDeg() const { return backDeg_; }
  bool backwards() const { return backwards_ && !arrived_; }
  bool arrived() const { return arrived_; }
  float atM() const { return arrived_ ? route_->totalM() : atM_; }
  float fromM() const { return fromM_; }  // where the walk along the route began

 private:
  struct Guess {
    float atM, cost, distanceM;
  };
  void scan(const LinePoint &here);
  void look(float atM, float east, float north);
  void close();
  float link(float fromM, float toM, float walkedM, float straightM, float seconds) const;
  bool guess(float seconds);
  void progress(float atM, float seconds);
  void watch(const Position &p);

  const Route *route_ = nullptr;
  std::vector<Guess> guesses_, found_;
  Guess valley_ = {};
  float ridgeM_ = 0;
  bool open_ = false, rising_ = false;

  bool started_ = false, restored_ = false;
  LinePoint last_ = {}, lastOn_ = {}, start_ = {};
  uint32_t lastMs_ = 0, lastOnMs_ = 0;
  float walkedM_ = 0;  // since the last position near the route

  bool joined_ = false, off_ = false, outside_ = false, away_ = false, arrived_ = false, backwards_ = false;
  uint32_t outsideMs_ = 0;
  float offM_ = 0, backDeg_ = 0;
  float atM_ = 0, fromM_ = 0;
  float extremeM_ = 0;  // farthest progress, or least when walking backwards
};

}  // namespace hike
