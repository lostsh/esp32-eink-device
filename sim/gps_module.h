// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Simulated L76K: its sentences for a walker whose true position is known.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include <algorithm>
#include <random>
#include <string>

static constexpr int64_t kChristmas = 1798189500;  // 2026-12-25 09:05:00 UTC, 10:05 in France
static constexpr double kLatitude = 45.3, kLongitude = 5.9;

inline std::string sentence(const std::string &body) {
  uint8_t sum = 0;
  for (const char c : body) sum ^= c;
  char end[8];
  snprintf(end, sizeof end, "*%02X\r\n", sum);
  return "$" + body + end;
}

template <class... A>
inline std::string format(const char *f, A... a) {
  char s[200];
  snprintf(s, sizeof s, f, a...);
  return s;
}

// Error with memory, as GPS errors have: standard deviation and correlation time.
struct Drift {
  double sigma, tau, value = 0;
  void step(std::mt19937 &rng, double s = 1) {
    const double k = exp(-s / tau);
    value = value * k + sigma * sqrt(1 - k * k) * std::normal_distribution<double>()(rng);
  }
};

struct Sky {
  double position, speed, altitude, hdop;
  int used;
};
static constexpr Sky kPerfect = {0, 0, 0, 0.8, 14}, kOpen = {2.5, 0.1, 4, 0.9, 14}, kForest = {6, 0.3, 8, 1.8, 8};

struct Walker {  // truth
  double east = 0, north = 0, altitude = 1000, heading = 0, speed = 0;
};

struct Module {
  explicit Module(const Sky &sky, uint32_t seed = 1) : rng(seed) { set(sky); }
  void set(const Sky &sky) {
    east.sigma = north.sigma = sky.position;
    up.sigma = sky.altitude;
    vEast.sigma = vNorth.sigma = sky.speed;
    hdop = sky.hdop;
    used = sky.used;
    for (Drift *d : {&east, &north}) d->tau = 60;
    up.tau = 150;
    vEast.tau = vNorth.tau = 3;
    if (!settled)
      for (Drift *d : {&east, &north, &up}) d->step(rng, 1e6);
    settled = true;
  }
  // The usual sentences of the L76K, in its order. `fix` false: searching.
  std::string burst(int64_t utc, const Walker &w, bool fix = true) {
    for (Drift *d : {&east, &north, &up, &vEast, &vNorth}) d->step(rng);
    const time_t t = utc;
    tm d;
    gmtime_r(&t, &d);
    const std::string time = format("%02d%02d%02d.000", d.tm_hour, d.tm_min, d.tm_sec);
    std::string s;
    if (!fix) {
      s = sentence("GNGGA,,,,,,0,00,25.5,,,,,,") + sentence("GNGLL,,,,,,V,N") +
          sentence("GNGSA,A,1,,,,,,,,,,,,,25.5,25.5,25.5,1") + sentence("GPGSV,1,1,02,05,,,18,12,,,21,0") +
          sentence("GNRMC,,V,,,,,,,,,,N,V") + sentence("GNZDA,,,,,,") + sentence("GPTXT,01,01,01,ANTENNA OK");
      return s;
    }
    const double e = w.east + east.value + white(0.2), n = w.north + north.value + white(0.2);
    const double latitude = latitude0 + n / 111143.0, longitude = remainder(longitude0 + e / eastPerDegree, 360);
    const double ve = w.speed * sin(w.heading) + vEast.value, vn = w.speed * cos(w.heading) + vNorth.value;
    const std::string place = coordinate(latitude, 2, "NS") + "," + coordinate(longitude, 3, "EW");
    double course = atan2(ve, vn) * 180 / M_PI;
    if (course < 0) course += 360;
    s = sentence("GNGGA," + time + "," + place +
                 format(",1,%02d,%.1f,%.1f,M,50.1,M,,", used, hdop, w.altitude + up.value + white(0.3)));
    s += sentence("GNGLL," + place + "," + time + ",A,A");
    s += sentence(format("GNGSA,A,3,05,12,15,18,24,25,29,,,,,,%.1f,%.1f,1.1,1", hdop * 1.6, hdop));
    s += sentence(format("GNGSA,A,3,19,20,22,29,35,,,,,,,,%.1f,%.1f,1.1,4", hdop * 1.6, hdop));
    s += sentence("GPGSV,2,1,07,05,43,190,31,12,28,240,38,15,51,300,41,18,63,050,44,0");
    s += sentence("GPGSV,2,2,07,24,20,140,29,25,14,270,,29,33,090,35,0");
    s += sentence("BDGSV,1,1,03,19,44,100,36,20,55,200,39,22,18,310,27,0");
    s += sentence("GNRMC," + time + ",A," + place +
                  format(",%.2f,%.2f,%02d%02d%02d,,,A,V", hypot(ve, vn) / 0.514444, course, d.tm_mday, d.tm_mon + 1,
                         d.tm_year % 100));
    s += sentence(format("GNVTG,%.2f,T,,M,%.2f,N,%.2f,K,A", course, hypot(ve, vn) / 0.514444, hypot(ve, vn) * 3.6));
    s += sentence("GNZDA," + time + format(",%02d,%02d,%d,00,00", d.tm_mday, d.tm_mon + 1, d.tm_year + 1900));
    return s + sentence("GPTXT,01,01,01,ANTENNA OK");
  }
  double white(double sigma) { return used && east.sigma ? sigma * std::normal_distribution<double>()(rng) : 0; }
  static std::string coordinate(double v, int digits, const char *sides) {
    const double a = fabs(v);
    const int degrees = a;
    return format("%0*d%08.5f,%c", digits, degrees, std::min(59.99999, (a - degrees) * 60), sides[v < 0]);
  }
  std::mt19937 rng;
  Drift east{}, north{}, up{}, vEast{}, vNorth{};
  double latitude0 = kLatitude, longitude0 = kLongitude, eastPerDegree = 78475;  // origin of the walk
  double hdop = 1;
  int used = 10;
  bool settled = false;
};
