// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "nmea.h"

#include <string.h>

#include <algorithm>

namespace gps {

static constexpr int kQuietMs = 300;  // a burst has no such hole; loop() may block longer, but then bytes are waiting

int32_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = y / 400, yoe = y - era * 400;
  const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

// Exact up to 15 digits, without locale. False if empty or if anything else than a number is found.
static bool number(const char *s, double &out) {
  const bool negative = *s == '-';
  s += negative;
  int64_t mantissa = 0;
  double scale = 1;
  int digits = 0;
  bool point = false, any = false;
  for (; *s; s++) {
    if (*s == '.' && !point) {
      point = true;
      continue;
    }
    if (*s < '0' || *s > '9') return false;
    any = true;
    if (digits == 15) {
      if (!point) return false;
      continue;
    }
    mantissa = mantissa * 10 + (*s - '0');
    digits += mantissa != 0;
    if (point) scale *= 10;
  }
  out = (negative ? -mantissa : mantissa) / scale;
  return any;
}

static bool number(const char *s, double low, double high, float &out) {
  double v;
  if (!number(s, v) || v < low || v > high) return false;
  out = v;
  return true;
}

static bool integer(const char *s, int size, int low, int high, int &out) {
  int v = 0;
  for (int i = 0; i < size; i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (s[i] - '0');
  }
  if (!size || v < low || v > high) return false;
  out = v;
  return true;
}
static bool integer(const char *s, int low, int high, int &out) {
  const size_t size = strlen(s);
  return size <= 4 && integer(s, size, low, high, out);
}

static bool timeOfDay(const char *s, int32_t &ms) {
  int h, m, sec;
  double fraction = 0;
  if (strlen(s) < 6 || !integer(s, 2, 0, 23, h) || !integer(s + 2, 2, 0, 59, m) || !integer(s + 4, 2, 0, 59, sec))
    return false;
  if (s[6] && (s[6] != '.' || (s[7] && !number(s + 6, fraction)))) return false;
  ms = ((h * 60 + m) * 60 + sec) * 1000 + static_cast<int>(fraction * 1000);
  return true;
}

static bool date(int y, int m, int d, int32_t &day) {
  static const uint8_t kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12 || d < 1 || d > kDays[m - 1] + (m == 2 && y % 4 == 0)) return false;
  day = daysFromCivil(y, m, d);
  return true;
}

// "4526.12345","N" -> degrees.
static bool angle(const char *s, const char *side, const char *sides, int max, double &out) {
  double v;
  if (!number(s, v) || v < 0 || !side[0] || side[1] || (side[0] != sides[0] && side[0] != sides[1])) return false;
  const int degrees = static_cast<int>(std::min(v, 99999.0) / 100);
  const double minutes = v - degrees * 100;
  if (minutes >= 60) return false;
  out = degrees + minutes / 60;
  if (out > max) return false;
  if (side[0] == sides[1]) out = -out;
  return true;
}

bool Decoder::push(char c, int64_t now, Epoch &done) {
  // After a hole, what was received is another burst, even if it lost its last sentences.
  const bool complete = quiet(now, done);
  byteAt_ = now;
  if (c == '$') {
    inside_ = true;
    size_ = 0;
    lineAt_ = now;
  }
  if (complete || c == '$') return complete;
  if (!inside_) return false;
  if (c == '\r' || c == '\n') {
    inside_ = false;
    line_[size_] = 0;
    return sentence(done);
  }
  if (c < 0x20 || c > 0x7E || size_ == kMaxLine)
    inside_ = false;
  else
    line_[size_++] = c;
  return false;
}

bool Decoder::quiet(int64_t now, Epoch &done) { return kinds_ && now - byteAt_ >= kQuietMs && take(done); }

static int hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c |= 0x20;
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool Decoder::sentence(Epoch &done) {
  if (size_ < 9 || line_[size_ - 3] != '*') return false;
  uint8_t sum = 0;
  for (size_t i = 0; i < size_ - 3; i++) sum ^= line_[i];
  const int high = hex(line_[size_ - 2]), low = hex(line_[size_ - 1]);
  if (high < 0 || low < 0 || sum != high * 16 + low) return false;
  talking_ = true;

  line_[size_ - 3] = 0;
  const char *f[kMaxFields];
  int n = 0;
  for (char *p = line_; p && n < kMaxFields;) {
    f[n++] = p;
    p = strchr(p, ',');
    if (p) *p++ = 0;
  }
  if (strlen(f[0]) != 5 || (f[0][0] != 'G' && strncmp(f[0], "BD", 2))) return false;
  static const struct {
    char name[4];
    Kind kind;
    int fields;
  } kKinds[] = {{"GGA", GGA, 10}, {"RMC", RMC, 10}, {"GSA", GSA, 17},
                {"GSV", GSV, 4},  {"VTG", VTG, 8},  {"ZDA", ZDA, 5}};
  for (const auto &k : kKinds) {
    if (strcmp(f[0] + 2, k.name)) continue;
    if (n < k.fields) return false;
    // A new burst: another time or, while the module does not know the time, the same sentence again.
    int32_t time = -1;
    const bool timed = k.kind & (GGA | RMC | ZDA);
    if (timed) timeOfDay(f[1], time);
    const bool next =
        (time >= 0 && epoch_.timeOfDayMs >= 0 && time != epoch_.timeOfDayMs) || (timed && (kinds_ & k.kind));
    bool complete = next && take(done);
    if (timed && !(kinds_ & (GGA | RMC | ZDA))) epoch_.at = lineAt_;
    if (time >= 0) epoch_.timeOfDayMs = time;
    merge(k.kind, f, n);
    kinds_ |= k.kind;
    // The L76K ends with RMC, or only adds sentences without interest: do not wait for the next second.
    constexpr uint8_t kAll = GGA | GSA | GSV | RMC;
    if (!complete && k.kind == RMC && (kinds_ & kAll) == kAll) complete = take(done);
    return complete;
  }
  return false;
}

void Decoder::position(const char *const *f) {
  double latitude, longitude;
  if (angle(f[0], f[1], "NS", 90, latitude) && angle(f[2], f[3], "EW", 180, longitude) &&
      (latitude != 0 || longitude != 0)) {
    epoch_.latitude = latitude;
    epoch_.longitude = longitude;
    hasPosition_ = true;
  } else {
    refused_ = true;
  }
}

void Decoder::merge(Kind kind, const char *const *f, int n) {
  switch (kind) {
    case GGA: {
      int quality;
      if (!integer(f[6], 1, 5, quality)) refused_ = true;  // 0 none, 6 dead reckoning, 7 manual, 8 simulated
      position(f + 2);
      integer(f[7], 0, 99, epoch_.used);
      number(f[8], 0, 100, epoch_.hdop);
      epoch_.hasAltitude = number(f[9], -500, 18000, epoch_.altitudeM);
      break;
    }
    case RMC: {
      if (strcmp(f[2], "A") || (n > 12 && f[12][0] && !strchr("ADFPR", f[12][0]))) refused_ = true;
      position(f + 3);
      float knots;
      if (number(f[7], 0, 1000, knots)) {
        epoch_.hasSpeed = true;
        epoch_.speedMs = knots * 0.514444f;
      }
      epoch_.hasCourse = number(f[8], 0, 360, epoch_.courseDeg);
      int d, m, y;
      if (strlen(f[9]) == 6 && integer(f[9], 2, 1, 31, d) && integer(f[9] + 2, 2, 1, 12, m) &&
          integer(f[9] + 4, 2, 0, 99, y))
        date(2000 + y, m, d, epoch_.day);
      break;
    }
    case GSA: {
      int type;
      if (integer(f[2], 1, 3, type)) epoch_.fixType = std::max(epoch_.fixType, type);
      for (int i = 3; i < 15; i++) gsaUsed_ += f[i][0] != 0;
      if (!(kinds_ & GGA)) number(f[16], 0, 100, epoch_.hdop);
      break;
    }
    case GSV: {
      int part;
      if (!integer(f[2], 1, 9, part)) break;
      const char *const at = strchr("PLABQ", f[0][0] == 'B' ? 'B' : f[0][1]);
      Sky &sky = sky_[at && *at ? at - "PLABQ" : 5];
      if (part == 1) sky.signal = 0;  // some modules send one series per frequency
      for (int i = 4; i + 3 < n; i += 4) {
        int db;
        if (!integer(f[i + 3], 1, 99, db)) continue;
        sky.signal++;
        epoch_.bestDb = std::max(epoch_.bestDb, db);
      }
      sky.best = std::max(sky.best, sky.signal);
      epoch_.hasSky = true;
      break;
    }
    case VTG:
      if (!epoch_.hasSpeed && number(f[7], 0, 1800, epoch_.speedMs)) {
        epoch_.hasSpeed = true;
        epoch_.speedMs /= 3.6f;
        epoch_.hasCourse = number(f[1], 0, 360, epoch_.courseDeg);
      }
      break;
    case ZDA: {
      int d, m, y;
      if (integer(f[2], 1, 31, d) && integer(f[3], 1, 12, m) && integer(f[4], 1980, 2099, y)) date(y, m, d, epoch_.day);
      break;
    }
  }
}

bool Decoder::take(Epoch &done) {
  epoch_.valid = hasPosition_ && !refused_ && epoch_.fixType != 1;
  if (epoch_.used < 0 && (kinds_ & GSA)) epoch_.used = gsaUsed_;
  for (const Sky &sky : sky_) epoch_.heard += sky.best;
  // The end of a burst already delivered by quiet().
  const bool late = epoch_.timeOfDayMs >= 0 && epoch_.timeOfDayMs == lastTime_;
  const bool complete = (kinds_ & (GGA | RMC)) && !late;
  if (epoch_.timeOfDayMs >= 0) lastTime_ = epoch_.timeOfDayMs;
  if (complete) done = epoch_;
  epoch_ = Epoch();
  kinds_ = 0;
  hasPosition_ = refused_ = false;
  gsaUsed_ = 0;
  for (Sky &sky : sky_) sky = {};
  return complete;
}

}  // namespace gps
