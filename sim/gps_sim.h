// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Fake GPS, driven by test_gps.cpp. The states follow the contract of gps/service.h; positions,
// distances and errors are set by the test.
#include "gps/service.h"

struct GpsSim {
  gps::Status status;
  bool shared = false;
  time_t utc = 0;  // 0: satellite time not reliable
  std::vector<gps::Point> shape;
  double startLatitude = 0, startLongitude = 0;  // where it starts
  float walkedM = 0;
  gps::Result startResult = gps::Result::Ok;
  uint32_t revision = 0;
  int calls = 0;  // turnOn() and turnOff()

  void pass(uint32_t seconds);  // advances the durations, ages and countdowns
  void locate(double latitude, double longitude, float altitudeM, float speedKmh, float courseDeg);
  void lose();                           // no position any more, the last one ages
  void rest(uint32_t seconds);           // long hike: off until the next point
  void walk(float eastM, float northM);  // one more recorded point, relative to the previous one
};
extern GpsSim gpsSim;
