// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "service.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <memory>

#include "follower.h"
#include "gps/service.h"
#include "hal/power.h"
#include "hal/rtc.h"
#include "hal/storage.h"
#include "route.h"
#include "sun.h"

namespace hike {

static constexpr char kFile[] = "/cache/hike.txt";
static constexpr float kSaveM = 500;         // progress lost by a restart, at most
static constexpr uint32_t kTimesMs = 60000;  // standing still, the arrival is later and later
static constexpr float kMaxHdop = 10;
static constexpr uint32_t kWarmMs = 8000;  // the first positions after a loss are still converging

// Seconds for one metre. 4 km/h, 400 m of ascent or 800 m of descent per hour, added: within 17 % of the rule of the
// walking associations (DIN 33466: 4 km/h, 300 m/h, 500 m/h, the smaller time counts for half) on slopes up to 30 %,
// but it can be applied to totals.
static constexpr float kFlatS = 0.9f, kUpS = 9, kDownS = 4.5f;
// The walk so far corrects the rule little by little: after this time, for half.
static constexpr float kTrustS = 1800;
static constexpr float kMinPace = 0.5f, kMaxPace = 3;
static constexpr float kPaceStepM = 100;

static float effort(float metres, float ascent, float descent) {
  return std::min(3e7f, metres * kFlatS + ascent * kUpS + descent * kDownS);  // a year: a hostile file
}

namespace {
struct Service {
  Guide guide;
  Route route;
  std::unique_ptr<Loader> loader;
  Follower follower;

  std::string mapFile;
  int margin = 60;
  bool unsaved = false;
  float savedM = 0;
  float resumeM = -1, resumeFromM = 0;  // progress before a restart, for the end of the loading

  uint32_t gpsRevision = 0, seenMs = 0, timesMs = 0, lostMs = 0;
  bool seen = false, rested = false;
  double latitude = 0, longitude = 0;  // last position used

  // Time by the rule and real time of what was walked: before the route, and along it without a recording.
  float approachS = 0, ruleS = 0, realS = 0;
  float paceFromM = -1, movingS = 0;
};
}  // namespace

static Service s;
static uint32_t changes = 0;

// --- Settings and progress on the SD card ---

static void save() {
  s.unsaved = false;
  s.savedM = s.follower.atM();
  const bool walking = s.follower.joined();
  char numbers[120];
  snprintf(numbers, sizeof numbers, "margin %d\nreversed %d\nprogress %.0f %.0f %.0f %.0f %.0f\n", s.margin,
           s.guide.reversed, walking ? s.follower.atM() : s.resumeM, walking ? s.follower.fromM() : s.resumeFromM,
           s.approachS, s.ruleS, s.realS);
  storage::write(kFile, "map " + s.mapFile + "\nroute " + s.guide.file + "\n" + numbers);
}

static void restore() {
  std::string text;
  if (!storage::read(kFile, text, 4096)) return;
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.size(), text.find('\n', at));
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    const size_t space = std::min(line.size(), line.find(' '));
    const std::string key = line.substr(0, space);
    const std::string value = space < line.size() ? line.substr(space + 1) : "";
    float v[5];
    if (key == "map" && value[0] == '/')
      s.mapFile = value;
    else if (key == "route" && value[0] == '/')
      s.guide.file = value;
    else if (key == "reversed")
      s.guide.reversed = value == "1";
    else if (key == "margin" && std::count(std::begin(kMargins), std::end(kMargins), atoi(value.c_str())))
      s.margin = atoi(value.c_str());
    else if (key == "progress" && sscanf(value.c_str(), "%f %f %f %f %f", v, v + 1, v + 2, v + 3, v + 4) == 5 &&
             std::all_of(v, v + 5, [](float x) { return x >= -1 && x < 1e7f; })) {
      s.resumeM = v[0];
      s.resumeFromM = std::max(0.0f, v[1]);
      s.approachS = std::max(0.0f, v[2]);
      s.ruleS = std::max(0.0f, v[3]);
      s.realS = std::max(0.0f, v[4]);
    }
  }
}

// --- Times ---

static float forward(float fromM, float toM) {
  float up0, down0, up1, down1;
  s.route.climb(fromM, up0, down0);
  s.route.climb(toM, up1, down1);
  return effort(toM - fromM, up1 - up0, down1 - down0);
}
static float back(float fromM, float toM) {
  float up0, down0, up1, down1;
  s.route.climb(fromM, up0, down0);
  s.route.climb(toM, up1, down1);
  return effort(toM - fromM, down1 - down0, up1 - up0);
}

static bool clock(time_t *utc) {
  tm local;
  if (!rtc::now(&local)) return gps::satelliteTime(utc);
  *utc = mktime(&local);
  return true;
}

// Real time over the time by the rule.
static float pace(const gps::Track &track) {
  float rule = s.ruleS, real = s.realS;
  const float recorded = effort(track.distanceM, track.ascentM, track.descentM);
  if (track.state != gps::Recording::Idle && recorded >= rule) {
    rule = recorded;
    real = track.movingS;
  }
  return std::min(kMaxPace, std::max(kMinPace, (real + kTrustS) / (rule + kTrustS)));
}

static time_t latestTurn(time_t now, float pace) {
  const Follower &f = s.follower;
  const float at = f.atM(), from = f.fromM(), total = s.route.totalM();
  if (f.backwards() || from > at + kPaceStepM) return 0;  // on the way back already
  const float left = s.guide.sunset - s.margin * 60 - now;
  const float start = std::min(from, at);
  const auto returning = [&](float turnM) { return pace * (back(start, turnM) + s.approachS); };
  if (s.route.loop) {
    // Joined in the middle, unless the recording says that the walk began at the start of the route.
    const float skipped = forward(0, start);
    const float ahead = pace * (forward(at, total) + (s.approachS < skipped / 2 ? skipped : 0));
    if (ahead <= left || ahead <= returning(at)) return 0;
  }
  if (returning(at) >= left) return now + lroundf(left - returning(at));
  if (pace * forward(at, total) + returning(total) <= left) return now + lroundf(left - returning(total));
  float low = at, high = total;
  while (high - low > 10) {
    const float middle = (low + high) / 2;
    (pace * forward(at, middle) + returning(middle) <= left ? low : high) = middle;
  }
  return now + lroundf(pace * forward(at, low));
}

static void computeTimes(const gps::Track &track) {
  Guide &g = s.guide;
  g.arrival = g.sunset = g.turnBack = 0;
  if (!g.placed || !g.positionAt) return;
  g.sunset = sunset(s.latitude, s.longitude, g.positionAt);
  if (!g.joined) return;
  const float p = pace(track);
  const time_t now = g.positionAt;
  if (!g.arrived) {
    const long at = now + lroundf(p * forward(s.follower.atM(), s.route.totalM()));
    g.arrival = (at + 150) / 300 * 300;
  }
  if (g.sunset) g.turnBack = latestTurn(now, p) / 300 * 300;
}

// --- Position ---

// Without a recording, the pace is measured along the route, by steps longer than the errors of the GPS.
static void measurePace(const gps::Track &track) {
  const Follower &f = s.follower;
  const float walked = f.atM() - s.paceFromM;
  if (track.state != gps::Recording::Idle) {
    s.paceFromM = -1;
  } else if (s.paceFromM < 0 || f.off() || f.backwards() || walked < -kPaceStepM / 2 || walked > 3 * kPaceStepM) {
    s.paceFromM = f.joined() && !f.off() ? f.atM() : -1;
    s.movingS = 0;
  } else if (walked >= kPaceStepM) {
    s.ruleS += forward(s.paceFromM, f.atM());
    s.realS += s.movingS;
    s.paceFromM = f.atM();
    s.movingS = 0;
  }
}

static void place() {
  Guide &g = s.guide;
  const Follower &f = s.follower;
  g.placed = true;
  g.joined = f.joined();
  g.off = f.off();
  g.offM = lroundf(std::min(4e7f, f.offM()));
  g.backDeg = f.backDeg();
  g.backwards = f.backwards();
  g.arrived = f.arrived();
  float up, down, allUp, allDown;
  s.route.climb(f.atM(), up, down);
  s.route.climb(s.route.totalM(), allUp, allDown);
  g.doneM = lroundf(f.atM());
  g.leftM = g.totalM - std::min(g.totalM, g.doneM);
  g.ascentLeftM = lroundf(std::max(0.0f, allUp - up));
}

static void listen(uint32_t nowMs) {
  const uint32_t revision = gps::revision();
  if (s.seen && revision == s.gpsRevision) return;
  const gps::Status status = gps::status();
  const gps::Fix &fix = status.fix;
  const uint32_t elapsed = nowMs - s.seenMs;
  if (s.seen && fix.valid && fix.speedKmh > 0 && elapsed < 10000) s.movingS += elapsed / 1000.0f;
  s.gpsRevision = revision;
  s.seenMs = nowMs;
  s.seen = true;
  if (!fix.valid) s.lostMs = nowMs;
  if (status.fixAgeS == UINT32_MAX || fix.hdop > kMaxHdop) return;

  // Off or lost: the last position still counts, once. Resting: it is the one that was saved, and there is no other.
  const bool resting = status.power == gps::Power::Resting;
  const bool moved = fix.latitude != s.latitude || fix.longitude != s.longitude;
  const bool final = resting && !s.rested;
  s.rested = resting;
  if (!fix.valid && !moved && !final && s.guide.placed) return;
  if (fix.valid && nowMs - s.lostMs < kWarmMs && s.guide.placed) return;

  Position p;
  p.latitude = fix.latitude;
  p.longitude = fix.longitude;
  p.hdop = fix.hdop;
  p.speedKmh = fix.speedKmh;
  p.atMs = fix.valid ? nowMs : nowMs - std::min<uint32_t>(status.fixAgeS, 86400) * 1000;
  p.single = resting;
  const bool joined = s.follower.joined();
  const bool changed = s.follower.move(p);
  if (!changed && s.guide.placed && (!fix.valid || nowMs - s.timesMs < kTimesMs)) return;
  s.latitude = fix.latitude;
  s.longitude = fix.longitude;
  s.timesMs = nowMs;
  if (!joined && s.follower.joined()) {
    const gps::Track &t = status.track;
    if (t.state != gps::Recording::Idle) s.approachS = effort(t.distanceM, t.ascentM, t.descentM);
    s.unsaved = true;
  }
  const Guide before = s.guide;
  measurePace(status.track);
  place();
  time_t utc;
  s.guide.positionAt = clock(&utc) ? utc - std::min<uint32_t>(status.fixAgeS, 86400) : 0;
  computeTimes(status.track);
  if (fabsf(s.follower.atM() - s.savedM) >= kSaveM) s.unsaved = true;
  if (changed || s.guide.arrival != before.arrival || s.guide.turnBack != before.turnBack || !before.placed) changes++;
}

// --- Route ---

static void forgetProgress() {
  s.resumeM = -1;
  s.resumeFromM = s.approachS = s.ruleS = s.realS = 0;
}

static void describe() {
  Guide &g = s.guide;
  g.hasAltitudes = s.route.hasAltitudes;
  g.loop = s.route.loop;
  g.totalM = lroundf(s.route.totalM());
  g.totalAscentM = lroundf(s.route.points.back().ascentM);
}

// Follows the route from there, whatever was known of the position.
static void startAt(float atM, float fromM) {
  s.follower.begin(&s.route, atM, fromM);
  s.guide.placed = false;
  s.paceFromM = -1;
  s.seen = false;
  s.rested = false;
  changes++;
}

static void load() {
  Guide fresh;
  fresh.file = s.guide.file;
  fresh.reversed = s.guide.reversed;
  fresh.route = State::Loading;
  s.guide = fresh;
  s.route = Route();
  s.follower = Follower();
  const size_t slash = fresh.file.rfind('/') + 1;
  s.guide.name = fresh.file.substr(slash, fresh.file.rfind('.') - slash);
  s.loader.reset(new Loader(fresh.file));
  changes++;
}

static void loaded() {
  s.guide.error = s.loader->error;
  if (!s.loader->route.name.empty()) s.guide.name = s.loader->route.name;
  s.guide.route = s.guide.error ? State::Failed : State::Ready;
  if (!s.guide.error) {
    s.route = std::move(s.loader->route);
    if (s.guide.reversed) s.route.reverse();
    describe();
    startAt(s.resumeM, s.resumeFromM);
  }
  s.loader.reset();
  changes++;
}

uint32_t revision() { return changes; }
Guide guide() { return s.guide; }
const std::vector<LinePoint> &line() { return s.route.points; }

void follow(const std::string &file) {
  s.guide.file = file;
  s.guide.reversed = false;
  forgetProgress();
  s.unsaved = true;
  load();
}

void reverse() {
  if (s.guide.route == State::None) return;
  s.guide.reversed = !s.guide.reversed;
  s.unsaved = true;
  changes++;
  if (s.guide.route != State::Ready) return forgetProgress();
  const float total = s.route.totalM(), at = s.follower.atM(), from = s.follower.fromM();
  // Near the ends of a loop, the walk begins now: it is at its start, not at its end.
  const bool known = s.follower.joined() && !(s.route.loop && (at < kPaceStepM * 3 || total - at < kPaceStepM * 3));
  s.route.reverse();
  if (!known) s.approachS = 0;
  describe();
  s.resumeM = -1;
  startAt(known ? total - at : -1, total - from);
}

void stopFollowing() {
  s.guide = Guide();
  s.route = Route();
  s.follower = Follower();
  s.loader.reset();
  forgetProgress();
  s.unsaved = true;
  changes++;
}

std::string mapFile() { return s.mapFile; }
void setMap(const std::string &file) {
  if (file == s.mapFile) return;
  s.mapFile = file;
  s.unsaved = true;
}

int marginMin() { return s.margin; }
void setMargin(int minutes) {
  if (minutes == s.margin) return;
  s.margin = minutes;
  s.unsaved = true;
  computeTimes(gps::status().track);
  changes++;
}

// --- main.cpp ---

void begin() {
  s = Service();
  restore();
  s.savedM = std::max(0.0f, s.resumeM);
  if (power::unstable()) {
    // A map or a route may be the cause: they are not opened again until someone chooses them.
    s.mapFile.clear();
    if (s.guide.file.empty()) return;
    s.guide.route = State::Failed;
    s.guide.error = "Not opened: the device restarted several times. Choose it again.";
  } else if (!s.guide.file.empty()) {
    load();
  }
}

void update(uint32_t nowMs) {
  if (s.unsaved) save();
  if (s.loader) {
    if (s.loader->step()) loaded();
  } else if (s.guide.route == State::Ready) {
    listen(nowMs);
  }
}

bool busy() { return s.loader != nullptr; }

}  // namespace hike
