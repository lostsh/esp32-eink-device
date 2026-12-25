// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// NMEA 0183: bytes in, one Epoch per one-second burst out. No allocation.
#include <stddef.h>
#include <stdint.h>

namespace gps {

struct Epoch {
  int64_t at = 0;            // caller's clock at the first byte of the first timed sentence
  int32_t timeOfDayMs = -1;  // UTC, -1 if unknown
  int32_t day = -1;          // days since 1970, -1 if unknown
  bool valid = false;        // every sentence that has an opinion says that the position is good
  double latitude = 0, longitude = 0;
  bool hasAltitude = false, hasSpeed = false, hasCourse = false;
  float altitudeM = 0, speedMs = 0, courseDeg = 0;
  float hdop = 0;       // 0 if unknown
  int used = -1;        // satellites used, -1 if unknown
  int fixType = 0;      // 0 unknown, 1 none, 2 = 2D, 3 = 3D
  bool hasSky = false;  // `heard` and `bestDb` are known
  int heard = 0, bestDb = 0;
};

class Decoder {
 public:
  void reset() { *this = Decoder(); }
  // True if `done` was filled: this byte ended a burst or started the next one.
  bool push(char c, int64_t now, Epoch &done);
  // Same when the line has gone quiet: no need to wait for the next second.
  bool quiet(int64_t now, Epoch &done);
  bool talking() const { return talking_; }

 private:
  static constexpr size_t kMaxLine = 120;  // 82 in the standard, exceeded by some modules
  static constexpr int kMaxFields = 26;
  enum Kind : uint8_t { GGA = 1, RMC = 2, GSA = 4, GSV = 8, VTG = 16, ZDA = 32 };
  struct Sky {
    uint8_t signal, best;
  };  // satellites heard on the current and on the best signal

  bool sentence(Epoch &done);
  void merge(Kind kind, const char *const *f, int n);
  void position(const char *const *f);
  bool take(Epoch &done);

  char line_[kMaxLine + 1];
  size_t size_ = 0;
  bool inside_ = false, talking_ = false;
  int64_t lineAt_ = 0, byteAt_ = 0;

  Epoch epoch_;
  uint8_t kinds_ = 0;
  bool hasPosition_ = false, refused_ = false;
  int gsaUsed_ = 0;
  Sky sky_[6] = {};
  int32_t lastTime_ = -1;
};

int32_t daysFromCivil(int year, int month, int day);  // since 1970-01-01

}  // namespace gps
