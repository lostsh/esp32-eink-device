// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine.h"

#include <math.h>

#include <algorithm>

#include "geo.h"
#include "gpx.h"
#include "hal/storage.h"
#include "nmea.h"

namespace gps {

// --- Position ---
constexpr int kFixTimeoutMs = 5000;  // no valid position for this long: lost
constexpr int kLockEpochs = 3;       // positions that agree before they are believed, after a start or a loss
constexpr float kMaxHdop = 20;       // beyond that, not even worth showing
constexpr float kStartKmh = 1.5f, kStopKmh = 0.8f;  // standing still, the modules report up to 1 km/h
constexpr float kSpeedTauS = 4;                     // smoothing of the speed shown
constexpr float kMotionTauS = 10;                   // and of the velocity: its noise has no direction, a walk has one
constexpr float kAltitudeTauS = 20;                 // smoothing of the altitude: 2 m late on a steep path
constexpr int kSkyTimeoutMs = 10000;                // GSA and GSV may come less often than the position

// --- Time ---
constexpr int kTimeEpochs = 5;                  // seconds that agree...
constexpr int kTimeSpanMs = 9000;               // ...over this time at least
constexpr int kTimeJitterMs = 1500;             // loop() is blocked up to one second by the screen
constexpr int64_t kMaxTimeAgeMs = 3600000;      // the quartz drifts by less than 0.1 s in this time
constexpr int32_t kFirstDay = 20454;            // 2026-01-01; a 1024-week rollover gives an older date...
constexpr int32_t kLastDay = kFirstDay + 7000;  // ...or one after 2045

// --- Track, continuous ---
constexpr int kWarmEpochs = 5, kWarmMs = 9000;  // the first positions after power-on are still converging
constexpr float kStepM = 10;                    // between two points, times the hdop (1 to 2.5)
constexpr float kDepartM = 8;                   // the position must follow the speed by this much: a real departure
constexpr float kTurnM = 5;                     // coming back by this much from the farthest position: a hairpin
constexpr float kStillStepM = 30;               // the same as kStepM when the speed says that nobody moves
constexpr float kMaxLinkMs = 15;                // faster than that on average: not a walk, not linked
constexpr float kClimbM = 10;                   // smaller climbs and descents are taken for noise, times the hdop
constexpr int kWriteMs = 45000;                 // what a power cut can lose
constexpr int kMaxAbsenceS = 7200;              // a restart later than that is not the same walk

// --- Track, one point every few minutes ---
constexpr float kSparseFloorM = 15;  // two positions of the same place, minutes apart, times the hdop
constexpr float kSparseClimbM = 20;  // the altitude error is new at each start
// The service gives up after 45 s per minute of interval, 150 s at most: accept anything just before.
constexpr int kAttemptMs = 150000, kAttemptPerMinuteMs = 45000, kLastChanceMs = 20000;
constexpr float kSlowMs = 0.55f;  // 2 km/h: estimates the time spent moving between two points

constexpr int kRetryMs = 30000;       // SD card in trouble
constexpr size_t kShapePoints = 512;  // 6 KB

struct Place {
  double latitude = 0, longitude = 0;
};

static void offset(const Place &a, const Place &b, float &east, float &north) {
  geo::offset(a.latitude, a.longitude, b.latitude, b.longitude, east, north);
}
static float distance(const Place &a, const Place &b) {
  float east, north;
  offset(a, b, east, north);
  return hypotf(east, north);
}

// Ascent and descent between turning points: a change of direction counts once it exceeds `threshold`.
class Climb {
 public:
  void restart() {
    direction_ = 0;
    known_ = false;
  }
  void add(float altitude, float threshold) {
    if (!known_) {
      known_ = true;
      low_ = high_ = altitude;
      return;
    }
    if (direction_ > 0 && altitude > high_) ascent += altitude - high_;
    if (direction_ < 0 && altitude < low_) descent += low_ - altitude;
    high_ = std::max(high_, altitude);
    low_ = std::min(low_, altitude);
    if (direction_ <= 0 && altitude - low_ >= threshold) {
      ascent += altitude - low_;
      direction_ = 1;
      high_ = altitude;
    } else if (direction_ >= 0 && high_ - altitude >= threshold) {
      descent += high_ - altitude;
      direction_ = -1;
      low_ = altitude;
    }
  }
  float ascent = 0, descent = 0;

 private:
  bool known_ = false;
  int direction_ = 0;
  float low_ = 0, high_ = 0;
};

struct Engine::State {
  int64_t now = 0;  // ms, does not wrap
  uint32_t lastMs = 0;
  bool on = false, started = false;
  int interval = 0;
  Decoder decoder;
  uint32_t epochs = 0;

  // Position. `believed` is the last one, `candidate` the last one received.
  struct Sample {
    Place place;
    int64_t at = 0;
    int32_t timeOfDayMs = -1;
  } believed, candidate;
  bool hasPosition = false, locked = false;
  int agreeing = 0;
  int warm = 0;  // believed positions since powered(true)
  int64_t warmSince = 0;
  int64_t searchingSince = 0;
  Fix fix;
  int fixType = 0;
  int64_t fixTypeAt = 0, skyAt = 0, usedAt = 0, altitudeAt = 0, speedAt = 0;
  int used = 0, heard = 0, bestDb = 0;
  float hdop = 0;

  bool moving = false;                         // according to the speed
  bool walking = false;                        // and the position has followed
  Place departure;                             // where `moving` became true
  float speedMs = 0, eastMs = 0, northMs = 0;  // smoothed
  float altitude = 0;
  int altitudes = 0;

  // Time: UTC in ms at `anchorAt`.
  int64_t anchorUtc = 0, anchorAt = 0;
  int64_t agreeingSince = 0;
  int agreeingTimes = 0;

  // Track
  Track track;
  GpxWriter file;
  int64_t durationMs = 0, movingMs = 0;
  double distanceM = 0;
  Climb climb;
  bool newSegment = false, pointSaved = false;
  bool restored = false;  // after a restart, no new point yet
  bool unsure = false;    // same, and nobody knows how long the device was off
  Place last;             // last point saved
  uint32_t lastUtc = 0;
  int64_t lastAt = 0;
  int64_t attemptAt = 0;    // interval mode: a point has been wanted since then
  Place counted;            // last point included in the distance
  int64_t countedAt = 0;    // movingMs is known up to there
  uint32_t countedUtc = 0;  // same, when reading a file back
  Place farthest;           // since `last`
  TrackPoint farthestPoint;
  float farthestM = 0;
  int64_t writtenAt = 0;

  std::vector<Point> shape;
  Point shapeEnd = {};
  uint32_t shapeStride = 1, shapeCount = 0;
  bool shapeGap = false;
  Place origin;

  uint32_t missedPoints = 0;
  uint32_t revision = 1;
  int64_t revisedAt = 0;
  Status shown;

  // --- Clock ---
  int64_t at(uint32_t nowMs) const { return now + std::max<int32_t>(0, static_cast<int32_t>(nowMs - lastMs)); }
  void clock(uint32_t nowMs) {
    if (!started) {
      started = true;
      lastMs = nowMs;
    }
    const int64_t t = at(nowMs);
    if (t == now) return;
    if (track.state == Recording::Active) durationMs += t - now;
    now = t;
    lastMs = nowMs;
  }

  // --- Time ---
  bool timeKnown() const {
    return on && agreeingTimes >= kTimeEpochs && anchorAt - agreeingSince >= kTimeSpanMs &&
           now - anchorAt < kMaxTimeAgeMs;
  }
  int64_t utcAt(int64_t t) const { return anchorUtc + (t - anchorAt); }

  void learnTime(const Epoch &e) {
    if (!e.valid || e.day < 0 || e.timeOfDayMs < 0) return;
    const int64_t utc = e.day * 86400000LL + e.timeOfDayMs;
    const int64_t error = utc - utcAt(e.at);
    if (e.day < kFirstDay || e.day > kLastDay) {
      agreeingTimes = 0;
      return;
    }
    if (agreeingTimes && error > -kTimeJitterMs && error < kTimeJitterMs) {
      // A sentence is only ever late, never early: the least late one is right. The slow
      // decrease (1 ms per second) follows the drift of the quartz.
      anchorUtc = utcAt(e.at) + (error > 0 ? error : std::max<int64_t>(error, -1));
      agreeingTimes++;
    } else {
      anchorUtc = utc;
      agreeingTimes = 1;
      agreeingSince = e.at;
    }
    anchorAt = e.at;
  }

  // The position was computed at this second, whatever the delay of the sentence.
  uint32_t pointUtc(const Epoch &e) const {
    if (e.day >= 0 && e.timeOfDayMs >= 0) return (e.day * 86400000LL + e.timeOfDayMs) / 1000;
    return (utcAt(e.at) + 500) / 1000;
  }

  // --- Position ---
  // Seconds between two epochs: their own time, since several bursts may be read at once.
  static float seconds(const Sample &a, const Sample &b) {
    const float arrival = (b.at - a.at) / 1000.0f;
    if (a.timeOfDayMs >= 0 && b.timeOfDayMs >= 0) {
      const float s = ((b.timeOfDayMs - a.timeOfDayMs + 86400000) % 86400000) / 1000.0f;
      if (fabsf(s - arrival) < 5) return std::max(s, 0.1f);
    }
    return std::max(arrival, 0.1f);
  }

  void epoch(Epoch e) {
    epochs++;
    if (e.hasSky) {
      heard = e.heard;
      bestDb = e.bestDb;
      skyAt = e.at;
    }
    if (e.fixType) {
      fixType = e.fixType;
      fixTypeAt = e.at;
    } else if (now - fixTypeAt > kSkyTimeoutMs) {
      fixType = 0;
    }
    // A sentence may be damaged or missing: what it said a moment ago still holds.
    if (!e.valid) {
      used = 0;
      hdop = 0;
    } else if (e.used >= 0) {
      used = e.used;
      hdop = e.hdop;
      usedAt = e.at;
    } else if (usedAt && now - usedAt < kSkyTimeoutMs) {
      e.used = used;
      if (e.hdop == 0) e.hdop = hdop;
    }
    learnTime(e);
    if (e.valid && e.hdop <= kMaxHdop) position(e);
  }

  void position(const Epoch &e) {
    const Sample sample = {{e.latitude, e.longitude}, e.at, e.timeOfDayMs};
    if (locked && now - believed.at > kFixTimeoutMs) lose();
    const float speed = e.hasSpeed ? e.speedMs : 0;
    if (!locked) {
      const float s = seconds(candidate, sample);
      const bool agrees =
          agreeing && s < 5 && distance(candidate.place, sample.place) < 10 + (e.hasSpeed ? 2 + 1.5f * speed : 40) * s;
      agreeing = agrees ? agreeing + 1 : 1;
      candidate = sample;
      if (agreeing < kLockEpochs) return;
      // Somewhere else than before the loss: one of the two was wrong, or this is not a walk.
      if (hasPosition && distance(believed.place, sample.place) > 50 + kMaxLinkMs * seconds(believed, sample))
        breakTrack();
      locked = true;
    } else if (distance(believed.place, sample.place) >
               30 + (e.hasSpeed ? 5 + 1.5f * speed : 50) * seconds(believed, sample)) {
      return;  // a jump; if it lasts, the position is lost and then found there
    }
    const float elapsed = hasPosition ? seconds(believed, sample) : 0;
    const Sample previous = believed;
    believed = sample;
    hasPosition = true;
    agreeing = 0;
    if (!warm++) warmSince = now;
    motion(e, previous, elapsed);

    fix.valid = true;
    fix.latitude = e.latitude;
    fix.longitude = e.longitude;
    fix.hdop = e.hdop;
    const bool flat = fixType ? fixType < 3 : e.used >= 0 && e.used < 4;
    if (e.hasAltitude && !flat) {
      const float s = (now - altitudeAt) / 1000.0f;
      if (s > 30) altitudes = 0;
      altitudes++;
      altitude += (e.altitudeM - altitude) * std::max(1.0f / altitudes, std::min(1.0f, s / kAltitudeTauS));
      altitudeAt = now;
      fix.altitudeM = altitude;
    }
    fix.hasAltitude = altitudes && !flat && now - altitudeAt <= kFixTimeoutMs;
    if (track.state == Recording::Active) record(e, previous, elapsed);
  }

  void motion(const Epoch &e, const Sample &previous, float elapsed) {
    if (elapsed == 0 || elapsed > kFixTimeoutMs / 1000) {  // start over
      moving = walking = false;
      speedMs = eastMs = northMs = 0;
      elapsed = 1;
    }
    if (e.hasSpeed)
      speedAt = now;
    else if (speedAt && now - speedAt <= kFixTimeoutMs)
      return;  // RMC lost, the next one will do
    const float k = std::min(1.0f, elapsed / kSpeedTauS);
    float east = 0, north = 0;
    if (e.hasSpeed && e.hasCourse) {
      east = e.speedMs * sinf(e.courseDeg * float(M_PI / 180));
      north = e.speedMs * cosf(e.courseDeg * float(M_PI / 180));
    } else if (previous.at && now - previous.at <= kFixTimeoutMs) {
      offset(previous.place, believed.place, east, north);
      east /= elapsed;
      north /= elapsed;
    }
    const float slow = std::min(1.0f, elapsed / kMotionTauS);
    eastMs += (east - eastMs) * slow;
    northMs += (north - northMs) * slow;
    if (e.hasSpeed)
      speedMs += (e.speedMs - speedMs) * k;
    else
      speedMs = hypotf(eastMs, northMs);

    const bool before = moving;
    moving = hypotf(eastMs, northMs) * 3.6f >= (moving ? kStopKmh : kStartKmh);
    if (!before) departure = believed.place;
    walking = moving && (walking || distance(departure, believed.place) >= kDepartM * noise(e));
    fix.speedKmh = moving ? speedMs * 3.6f : 0;
    fix.hasCourse = moving;
    if (fix.hasCourse) {
      const float degrees = atan2f(eastMs, northMs) * float(180 / M_PI);
      fix.courseDeg = degrees < 0 ? degrees + 360 : degrees;
      if (fix.courseDeg >= 360) fix.courseDeg = 0;
    }
  }

  void lose() {
    if (locked) searchingSince = now;
    locked = false;
    agreeing = 0;
    fix.valid = false;
    fix.speedKmh = 0;
    fix.hasCourse = false;
  }

  // Turned off, not resting: at the next start, this position could be from another day and another place.
  void forget() {
    hasPosition = false;
    fix = Fix();
  }

  // --- Track ---
  static float noise(float hdop) { return std::min(2.5f, std::max(1.0f, hdop)); }
  static float noise(const Epoch &e) { return noise(e.hdop); }

  void clear() {
    file.begin();
    track = Track();
    durationMs = movingMs = 0;
    distanceM = 0;
    climb = Climb();
    newSegment = pointSaved = restored = unsure = false;
    attemptAt = now;
    farthestM = 0;
    shape.clear();
    shapeStride = 1;
    shapeCount = 0;
    shapeGap = false;
    missedPoints = 0;
  }

  bool settled() const { return warm >= kWarmEpochs && now - warmSince >= kWarmMs; }

  bool goodEnough(const Epoch &e) const {
    if (!timeKnown() || !settled()) return false;
    const float hdop = e.hdop;  // 0 if unknown: trust the module
    const int sats = e.used < 0 ? 99 : e.used;
    const bool flat = fixType && fixType < 3;
    if (interval) {
      // Demanding at first, then less and less: every second costs ten seconds of sleep.
      const int64_t waited = now - warmSince;
      const bool last =
          track.points && now - attemptAt >= std::min(kAttemptMs, interval * kAttemptPerMinuteMs) - kLastChanceMs;
      if (last || waited >= 60000) return hdop <= 10;
      if (waited < 20000) return !flat && hdop <= 1.5f && sats >= 6;
      if (waited < 40000) return !flat && hdop <= 3 && sats >= 5;
      return !flat && hdop <= 5 && sats >= 4;
    }
    // Under a cliff, a poor position every minute is better than nothing.
    if (track.points && now - lastAt > 60000) return hdop <= 10;
    return !flat && hdop <= 5 && sats >= 4;
  }

  TrackPoint point(const Epoch &e) const {
    TrackPoint p;
    p.latitude = lround(e.latitude * 1e7);
    p.longitude = lround(e.longitude * 1e7);
    if (p.longitude == 1800000000) p.longitude = -1800000000;  // excluded by the schema
    p.utc = pointUtc(e);
    p.hasAltitude = fix.hasAltitude;
    p.altitudeM = altitude;
    p.used = std::max(0, e.used);
    p.hdop10 = std::min(255L, lroundf(e.hdop * 10));
    return p;
  }

  void breakTrack() { newSegment = track.points > 0; }

  void record(const Epoch &e, const Sample &previous, float elapsed) {
    if (!interval && track.points && !newSegment) {
      const float walked = distance(previous.place, believed.place);
      if (elapsed * 1000 <= kFixTimeoutMs)
        movingMs += walking ? lroundf(elapsed * 1000) : 0;
      else if (walked > kStillStepM)
        movingMs += lroundf(1000 * std::min(elapsed, walked / kSlowMs));  // tunnel
      countedAt = now;
      if (walking && fix.hasAltitude && settled()) climb.add(altitude, kClimbM * noise(e));
    }
    if (pointSaved && interval) {
      if (now - lastAt < interval * 60000LL) return;
      pointSaved = false;  // the power stayed on
      attemptAt = now;
    }
    if (!goodEnough(e)) return;
    const Place here = believed.place;
    const TrackPoint p = point(e);
    if (!track.points || newSegment || interval) return save(here, p, noise(e));

    float d = distance(last, here);
    if (d >= farthestM) {
      farthestM = d;
      farthest = here;
      farthestPoint = p;
    } else if (walking && farthestM >= kTurnM * noise(e) && farthestM - d >= kTurnM * noise(e) * 0.8f) {
      const TrackPoint corner = farthestPoint;
      save(farthest, corner, noise(e));
      d = distance(last, here);
    }
    if (d >= (walking ? kStepM : kStillStepM) * noise(e)) save(here, p, noise(e));
  }

  void save(const Place &place, TrackPoint p, float noise) {
    if (track.points && p.utc <= lastUtc) {
      if (lastUtc - p.utc < 5) return;
      newSegment = true;  // the satellite time was corrected
    }
    if (restored) rejoin(place, p.utc);
    const bool first = track.points == 0;
    p.gap = newSegment;
    measure(place, p, noise);
    file.add(p);
    lastAt = now;
    pointSaved = true;
    if (first || interval) write();
  }

  // The restart is a tunnel: same walk if the distance makes sense.
  void rejoin(const Place &place, uint32_t utc) {
    restored = false;
    const float s = utc - lastUtc, d = distance(last, place);
    if (d > 50 + kMaxLinkMs * s || (unsure && s > kMaxAbsenceS)) breakTrack();
    if (newSegment) return;
    const int64_t away = std::max<int64_t>(0, llroundf(s * 1000) - (now - lastAt));
    durationMs += away;
    if (interval)
      countedAt = now - llroundf(s * 1000);
    else
      movingMs += std::min<int64_t>(away, llroundf(1000 * d / kSlowMs));
  }

  // A point read back from the file. `now` does not apply: the points have their own time.
  void replay(const TrackPoint &p) {
    const Place place = {p.latitude / 1e7, p.longitude / 1e7};
    newSegment = p.gap;
    if (track.points && !newSegment) {
      const float s = p.utc - lastUtc;
      durationMs += llroundf(s * 1000);
      if (!interval) movingMs += lroundf(1000 * std::min(s, distance(last, place) / kSlowMs));
    }
    countedAt = now - (p.utc - countedUtc) * 1000LL;
    measure(place, p, noise(p.hdop10 / 10.0f));
    if (countedAt == now) countedUtc = p.utc;
  }

  // Adds a point to the figures and to the shape.
  void measure(const Place &place, const TrackPoint &p, float noise) {
    const bool first = track.points == 0;
    if (first) origin = place;
    if (first || newSegment) {
      climb.restart();
      counted = place;
      countedAt = now;
    } else {
      const float d = distance(counted, place);
      const float s = (now - countedAt) / 1000.0f;
      if (!interval) {
        distanceM += d;
        counted = place;
      } else if (d >= kSparseFloorM * noise) {
        distanceM += d;
        counted = place;
        movingMs += lroundf(1000 * std::min(s, d / kSlowMs));
        countedAt = now;
      }
    }
    if (p.hasAltitude) climb.add(p.altitudeM, interval ? kSparseClimbM : kClimbM * noise);
    draw(place, newSegment);
    track.points++;
    last = farthest = place;
    farthestM = 0;
    lastUtc = p.utc;
    newSegment = false;
  }

  // Where the walker stands when the recording stops or pauses.
  void saveEnd() {
    if (!track.points || newSegment || interval || !fix.valid || !timeKnown()) return;
    const float d = distance(last, believed.place);
    if (d < kTurnM && now - lastAt < 60000) return;
    if (d > 2 * kStillStepM) return;
    TrackPoint p;
    p.latitude = lround(believed.place.latitude * 1e7);
    p.longitude = lround(believed.place.longitude * 1e7);
    p.utc = (utcAt(believed.at) + 500) / 1000;
    p.hasAltitude = fix.hasAltitude;
    p.altitudeM = altitude;
    p.used = used;
    p.hdop10 = std::min(255L, lroundf(fix.hdop * 10));
    save(believed.place, p, 1);
  }

  void write() {
    file.step();
    writtenAt = now;
  }
  void writeAll() {
    while (file.busy() && file.step()) {
    }
    writtenAt = now;
  }

  // --- Shape: one point out of shapeStride, a stride that doubles when the memory is full ---
  void draw(const Place &place, bool gap) {
    Point p;
    offset(origin, place, p.eastM, p.northM);
    p.gap = shapeGap |= gap;
    shapeEnd = p;
    if (shapeCount++ % shapeStride) return;
    if (shape.size() == kShapePoints) {
      p.gap |= thin(shape, 2);
      shapeStride *= 2;
    }
    shape.push_back(p);
    shapeGap = false;
  }
  // True if a gap was lost with the last points.
  static bool thin(std::vector<Point> &points, size_t stride) {
    size_t kept = 0;
    bool gap = false;
    for (size_t i = 0; i < points.size(); i++) {
      gap |= points[i].gap;
      if (i % stride) continue;
      points[kept] = points[i];
      points[kept++].gap = gap;
      gap = false;
    }
    points.resize(kept);
    return gap;
  }

  // --- Status ---
  Status status() const {
    Status s;
    s.satellitesUsed = on ? used : 0;
    s.satellitesSeen = on ? std::max(heard, used) : 0;
    s.bestSignalDb = on ? bestDb : 0;
    s.searchingS = on && !fix.valid ? (now - searchingSince) / 1000 : 0;
    s.fix = fix;
    if (hasPosition) s.fixAgeS = std::min<int64_t>((now - believed.at) / 1000, UINT32_MAX - 1);
    s.intervalMin = interval;
    s.missedPoints = missedPoints;
    s.track = track;
    s.track.file = file.path();
    s.track.error = file.failed() ? "Cannot write to the SD card" : nullptr;
    s.track.distanceM = lround(distanceM);
    s.track.ascentM = lroundf(climb.ascent);
    s.track.descentM = lroundf(climb.descent);
    s.track.durationS = durationMs / 1000;
    s.track.movingS = std::min(movingMs, durationMs) / 1000;
    return s;
  }

  static bool same(const Status &a, const Status &b, bool on) {
    const Fix &f = a.fix, &g = b.fix;
    const Track &t = a.track, &u = b.track;
    return a.satellitesUsed == b.satellitesUsed && a.satellitesSeen == b.satellitesSeen &&
           a.bestSignalDb == b.bestSignalDb && a.searchingS == b.searchingS && (!on || a.fixAgeS == b.fixAgeS) &&
           a.intervalMin == b.intervalMin && a.missedPoints == b.missedPoints && f.valid == g.valid &&
           f.latitude == g.latitude && f.longitude == g.longitude && f.hasAltitude == g.hasAltitude &&
           f.altitudeM == g.altitudeM && f.speedKmh == g.speedKmh && f.hasCourse == g.hasCourse &&
           f.courseDeg == g.courseDeg && f.hdop == g.hdop && t.state == u.state && t.file == u.file &&
           t.error == u.error && t.points == u.points && t.distanceM == u.distanceM && t.ascentM == u.ascentM &&
           t.descentM == u.descentM && t.durationS == u.durationS && t.movingS == u.movingS;
  }

  void changed() {
    shown = status();
    revision++;
    revisedAt = now;
  }
};

Engine::Engine() : s_(new State) {}
Engine::~Engine() { delete s_; }

void Engine::powered(bool on, uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (on == s.on) return;
  s.lose();
  s.on = on;
  s.searchingSince = s.now;
  s.decoder.reset();
  s.epochs = 0;
  s.agreeingTimes = 0;
  s.warm = s.altitudes = 0;
  s.fixType = s.used = s.heard = s.bestDb = 0;
  s.usedAt = s.speedAt = 0;
  s.attemptAt = s.now;
  s.moving = s.walking = false;
  s.farthestM = 0;
  if (on)
    s.pointSaved = false;
  else if (s.track.state == Recording::Idle)
    s.forget();
  s.changed();
}

void Engine::setInterval(int minutes) {
  if (minutes == s_->interval) return;
  s_->interval = std::max(0, minutes);
  s_->pointSaved = false;
  s_->attemptAt = s_->now;
  s_->changed();
}

bool Engine::pointSaved() const { return s_->interval && s_->pointSaved; }

void Engine::missed() {
  if (s_->track.state != Recording::Active) return;
  s_->missedPoints++;
  s_->changed();
}

void Engine::feed(const char *data, size_t size, uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (!s.on) return;
  Epoch e;
  for (size_t i = 0; i < size; i++)
    if (s.decoder.push(data[i], s.now, e)) s.epoch(e);
}

void Engine::tick(uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  Epoch e;
  if (s.on && s.decoder.quiet(s.now, e)) s.epoch(e);
  if (s.fix.valid && s.now - s.believed.at > kFixTimeoutMs) s.lose();
  if (s.now - s.skyAt > kSkyTimeoutMs) s.heard = s.bestDb = 0;
  const int wait = s.file.failed() ? kRetryMs : s.track.state == Recording::Active && !s.interval ? kWriteMs : 0;
  // More than one batch is only waiting after a failure: one per call, the rest without delay.
  if (s.file.busy() && (s.now - s.writtenAt >= wait || (!s.file.failed() && s.file.pending() > 64))) s.write();
  if (s.now - s.revisedAt >= 1000) {
    if (!State::same(s.shown, s.status(), s.on)) s.changed();
    s.revisedAt = s.now;
  }
}

bool Engine::talking() const { return s_->on && s_->decoder.talking(); }
uint32_t Engine::epochs() const { return s_->epochs; }
uint32_t Engine::revision() const { return s_->revision; }
Status Engine::status() const { return s_->status(); }

std::vector<Point> Engine::shape(size_t max) const {
  const State &s = *s_;
  if (!max || !s.track.points) return {};
  if (max == 1) return {s.shapeEnd};
  std::vector<Point> points = s.shape;
  if (s.shapeCount == 1) return points;
  if ((s.shapeCount - 1) % s.shapeStride == 0) points.pop_back();  // the latest point itself
  Point end = s.shapeEnd;
  end.gap |= State::thin(points, (points.size() + max - 2) / (max - 1));
  points.push_back(end);
  return points;
}

bool Engine::trackStart(double *latitude, double *longitude) const {
  *latitude = s_->origin.latitude;
  *longitude = s_->origin.longitude;
  return s_->track.points != 0;
}

Result Engine::start(uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (s.track.state == Recording::Paused) resume(nowMs);
  if (s.track.state == Recording::Active) return Result::Ok;
  std::vector<storage::Entry> files;
  if (!storage::list("/", files)) return Result::NoCard;
  s.writeAll();  // the end of the previous track
  s.clear();
  s.track.state = Recording::Active;
  s.changed();
  return Result::Ok;
}

bool Engine::reopen(const std::string &path, bool paused, int64_t offS, uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (path.empty() || s.track.state != Recording::Idle || (!paused && offS > kMaxAbsenceS)) return false;
  s.clear();
  if (!s.file.reopen(path, [&](const TrackPoint &p) { s.replay(p); }) || !s.track.points) {
    s.clear();
    return false;
  }
  s.lastAt = s.countedAt = s.now;
  s.restored = !paused;
  s.unsure = offS < 0;
  if (paused) s.breakTrack();
  s.track.state = paused ? Recording::Paused : Recording::Active;
  s.changed();
  return true;
}

const std::string &Engine::file() const { return s_->file.path(); }

void Engine::pause(uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (s.track.state != Recording::Active) return;
  s.saveEnd();
  s.track.state = Recording::Paused;
  s.breakTrack();
  s.writeAll();
  s.changed();
}

void Engine::resume(uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (s.track.state != Recording::Paused) return;
  s.track.state = Recording::Active;
  s.pointSaved = false;
  s.attemptAt = s.now;
  s.changed();
}

void Engine::stop(uint32_t nowMs) {
  State &s = *s_;
  s.clock(nowMs);
  if (s.track.state == Recording::Idle) return;
  if (s.track.state == Recording::Active) s.saveEnd();
  s.track.state = Recording::Idle;
  if (!s.on) s.forget();
  s.file.close();
  s.writeAll();
  s.changed();
}

void Engine::flush() { s_->writeAll(); }

const char *describe(Result result) {
  switch (result) {
    case Result::Ok:
      return "";
    case Result::NoCard:
      return "No SD card, or not formatted as FAT32";
  }
  return "";
}

bool Engine::satelliteTime(uint32_t nowMs, time_t *utc) const {
  const State &s = *s_;
  if (!s.timeKnown()) return false;
  if (utc) *utc = s.utcAt(s.at(nowMs)) / 1000;
  return true;
}

}  // namespace gps
