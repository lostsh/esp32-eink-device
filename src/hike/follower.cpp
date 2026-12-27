// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "follower.h"

#include <math.h>

#include <algorithm>

namespace hike {

static constexpr float kStepM = 8;  // smaller moves change nothing
static constexpr int32_t kStepMs = 5000;
static constexpr float kReachM = 75;   // parts of the route where the walker may be
static constexpr float kValleyM = 10;  // two parts are distinct when the distance rises by this much in between
static constexpr size_t kMaxGuesses = 16;

// Costs: 1 is a small surprise.
static constexpr float kNoiseM = 15;
static constexpr float kNoiseLastsM = 60;  // walked while the error of the GPS stays the same
static constexpr float kJump = 5;          // another part of the route, whatever the reason
static constexpr float kBackM = 30;        // walked backwards, for a cost of 1
static constexpr float kFastMs = 2.2f;
static constexpr float kSlackM = 25;

static constexpr float kBackOnM = 35;
static constexpr int32_t kOutsideMs = 25000;  // errors that large do not last
static constexpr float kFarM = 100;           // not an error
static constexpr float kSingleM = 25;         // more than kOffM, for a position that nothing confirms
static constexpr float kArrivalM = 30, kAwayM = 150, kLeaveM = 300;
static constexpr float kTurnedM = 200, kTurnedAgainM = 50;
static constexpr float kStrollKmh = 8;

void Follower::begin(const Route *route, float atM, float fromM) {
  *this = Follower();
  route_ = route;
  if (atM < 0) return;
  atM_ = extremeM_ = std::min(atM, route->totalM());
  fromM_ = std::min(fromM, route->totalM());
  joined_ = restored_ = true;
  away_ = fabsf(atM_ - fromM_) >= kAwayM;
  guesses_.push_back({atM_, 0, 0});
}

// --- Parts of the route near the walker ---

// Finds the local minima of the distance in `found_`, and the closest point. Between two points of the route it is
// never farther along the path than in a straight line: most of the points are skipped without any computation.
void Follower::scan(const LinePoint &here) {
  const Scale scale(here.latitude);
  const std::vector<LinePoint> &points = route_->points;
  found_.clear();
  offM_ = INFINITY;
  open_ = false;
  float clearM = 0, east = 0, north = 0;
  bool known = false;  // `east` and `north` are those of the previous point
  for (size_t i = 0; i < points.size(); i++) {
    const LinePoint &p = points[i];
    const bool linked = i && !p.gap;
    if (linked && p.atM < clearM) {
      known = false;
      continue;
    }
    if (!linked)
      close();
    else if (!known)
      scale.offset(here, points[i - 1], east, north);
    float toEast, toNorth;
    scale.offset(here, p, toEast, toNorth);
    if (linked) {
      const float de = toEast - east, dn = toNorth - north, square = de * de + dn * dn;
      const float t = square > 0 ? -(east * de + north * dn) / square : 0;
      if (t > 0 && t < 1) look(points[i - 1].atM + t * (p.atM - points[i - 1].atM), east + t * de, north + t * dn);
    }
    look(p.atM, toEast, toNorth);
    east = toEast;
    north = toNorth;
    known = true;
    clearM = p.atM + hypotf(east, north) - std::max(kReachM, offM_) - 2;
  }
  close();
}

void Follower::look(float atM, float east, float north) {
  const float d = hypotf(east, north);
  if (d < offM_) {
    offM_ = d;
    if (d > 0) backDeg_ = fmodf(atan2f(east, north) * float(180 / M_PI) + 360, 360);
  }
  if (d > kReachM) return close();
  if (!open_ || (rising_ && d < ridgeM_ - kValleyM)) {
    open_ = true;
    rising_ = false;
    valley_ = {atM, 0, d};
  } else if (rising_) {
    ridgeM_ = std::max(ridgeM_, d);
  } else if (d < valley_.distanceM) {
    valley_ = {atM, 0, d};
  } else if (d > valley_.distanceM + kValleyM) {
    found_.push_back(valley_);
    rising_ = true;
    ridgeM_ = d;
  }
}

void Follower::close() {
  if (open_ && !rising_) found_.push_back(valley_);
  open_ = false;
}

// --- Progress ---

// Cost of having gone from one distance along the route to another.
float Follower::link(float fromM, float toM, float walkedM, float straightM, float seconds) const {
  const float step = toM - fromM, detour = walkedM - straightM;
  if (restored_) return std::min(kJump, fabsf(step) / 1000);
  float cost;
  if (step < 0) {
    cost = std::max(0.0f, -step - detour) / kBackM;
  } else {
    const float most = std::max(walkedM, kFastMs * seconds) + kSlackM;
    const float excess = std::max(step - most, straightM - step - detour - kSlackM);
    // The closest one, if several are possible after a long time.
    cost = excess > 0 ? 1 + excess / 20 : std::max(0.0f, step - straightM - kSlackM) / most;
  }
  return std::min(kJump, cost);
}

// False if the walker is far from the route.
bool Follower::guess(float seconds) {
  // The start of a loop is also its end: arrived before leaving?
  const float total = route_->totalM();
  if (route_->loop && !away_ && found_.size() > 1 && found_.front().atM < kReachM)
    while (found_.size() > 1 && found_.back().atM > total - kReachM) found_.pop_back();
  if (found_.empty()) return false;

  const float straight = Scale(last_.latitude).distance(lastOn_, last_);
  const float weight = guesses_.empty() || restored_ ? 1 : std::min(1.0f, walkedM_ / kNoiseLastsM);
  const bool atStart = found_.front().atM < kReachM;  // and probably starting, even if the route comes back here
  float least = INFINITY;
  for (Guess &f : found_) {
    float cost = !guesses_.empty() ? INFINITY : 0.5f * f.atM / total + (atStart && f.atM > kReachM ? 3 : 0);
    for (const Guess &g : guesses_) cost = std::min(cost, g.cost + link(g.atM, f.atM, walkedM_, straight, seconds));
    f.cost = cost + 0.5f * weight * f.distanceM * f.distanceM / (kNoiseM * kNoiseM);
    least = std::min(least, f.cost);
  }
  std::sort(found_.begin(), found_.end(), [](const Guess &a, const Guess &b) { return a.cost < b.cost; });
  if (found_.size() > kMaxGuesses) found_.resize(kMaxGuesses);
  for (Guess &f : found_) f.cost -= least;
  guesses_ = found_;
  return true;
}

void Follower::progress(float atM, float seconds) {
  const float step = atM - atM_;
  const float most = std::max(walkedM_, kFastMs * seconds) + 2 * kSlackM;
  atM_ = atM;
  if (fabsf(step) > most) {  // a shortcut, or another guess
    // The way back is the one that was walked, not the part of the route that was skipped.
    if (step > 0) fromM_ = std::min(atM, fromM_ + step - walkedM_);
    extremeM_ = atM;
    backwards_ = false;
    return;
  }
  const float sign = backwards_ ? -1 : 1;
  extremeM_ = sign * std::max(sign * extremeM_, sign * atM);
  if (sign * (extremeM_ - atM) >= (backwards_ ? kTurnedAgainM : kTurnedM)) {
    backwards_ = !backwards_;
    extremeM_ = atM;
  }
}

// --- Off the route ---

void Follower::watch(const Position &p) {
  if (offM_ <= kBackOnM || (offM_ <= kOffM && !off_)) {
    off_ = outside_ = false;
    return;
  }
  if (offM_ <= kOffM) return;
  if (!outside_) outsideMs_ = p.atMs;
  const int32_t lasts = p.atMs - outsideMs_;
  const float noise = std::min(2.5f, std::max(1.0f, p.hdop));
  off_ |= !joined_ || lasts >= kOutsideMs || (outside_ && offM_ >= kFarM * noise) ||
          (p.single && offM_ >= kOffM + kSingleM * noise);
  outside_ = true;
}

bool Follower::move(const Position &p) {
  const LinePoint here = {p.latitude, p.longitude, false, 0, 0, 0};
  const int32_t waited = p.atMs - lastMs_;
  const float step = started_ ? Scale(p.latitude).distance(last_, here) : 0;
  if (started_ && !p.single && step < std::max(kStepM, offM_ / 50) && (!outside_ || off_ || waited < kStepMs))
    return false;
  if (!started_) {
    lastOnMs_ = p.atMs;
    start_ = here;
  }
  started_ = true;
  last_ = here;
  lastMs_ = p.atMs;
  walkedM_ += step;

  scan(here);
  watch(p);
  if (!joined_ && offM_ > kOffM) return true;
  const float seconds = std::max<int32_t>(0, p.atMs - lastOnMs_) / 1000.0f;
  if (!guess(seconds)) return true;
  if (joined_ && !restored_) {
    progress(guesses_[0].atM, seconds);
  } else {
    atM_ = extremeM_ = guesses_[0].atM;
    if (!joined_) {
      fromM_ = atM_;
      start_ = here;
    }
  }
  joined_ = true;
  restored_ = false;
  lastOn_ = here;
  lastOnMs_ = p.atMs;
  walkedM_ = 0;

  const float total = route_->totalM();
  away_ |= Scale(here.latitude).distance(start_, here) >= std::min(kAwayM, total / 4);
  if (!arrived_)
    arrived_ = away_ && offM_ <= kOffM && total - atM_ <= kArrivalM;
  else if (atM_ > kLeaveM && atM_ < total - kLeaveM && p.speedKmh < kStrollKmh)
    arrived_ = false;  // goes on: another lap, or the way back
  return true;
}

}  // namespace hike
