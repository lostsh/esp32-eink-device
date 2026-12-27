// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sun.h"

#include <math.h>
#include <stdint.h>

namespace hike {

static constexpr double kDegree = M_PI / 180;
static constexpr double kZenith = 90.833;  // refraction, and the upper edge of the sun

// Equations of the NOAA solar calculator (from Meeus, "Astronomical Algorithms").
// Minutes after 0 h UTC of this day (since 1970), NAN if the sun does not set. `minute`: when to compute the sun.
static double setting(int64_t day, double minute, double latitude, double longitude) {
  const double t = (day - 10957.5 + minute / 1440) / 36525;  // Julian centuries since 2000-01-01, 12 h
  const double meanLongitude = fmod(280.46646 + t * (36000.76983 + t * 0.0003032), 360) * kDegree;
  const double anomaly = (357.52911 + t * (35999.05029 - 0.0001537 * t)) * kDegree;
  const double eccentricity = 0.016708634 - t * (0.000042037 + 0.0000001267 * t);
  const double center = sin(anomaly) * (1.914602 - t * (0.004817 + 0.000014 * t)) +
                        sin(2 * anomaly) * (0.019993 - 0.000101 * t) + sin(3 * anomaly) * 0.000289;
  const double node = (125.04 - 1934.136 * t) * kDegree;
  const double apparent = meanLongitude + (center - 0.00569 - 0.00478 * sin(node)) * kDegree;
  const double obliquity = (23.439291 - t * 0.0130042 + 0.00256 * cos(node)) * kDegree;
  const double declination = asin(sin(obliquity) * sin(apparent));

  const double y = tan(obliquity / 2) * tan(obliquity / 2);
  const double equation =  // sundial minus clock, in minutes
      4 / kDegree *
      (y * sin(2 * meanLongitude) - 2 * eccentricity * sin(anomaly) +
       4 * eccentricity * y * sin(anomaly) * cos(2 * meanLongitude) - y * y / 2 * sin(4 * meanLongitude) -
       1.25 * eccentricity * eccentricity * sin(2 * anomaly));
  const double hourAngle = (cos(kZenith * kDegree) - sin(latitude * kDegree) * sin(declination)) /
                           (cos(latitude * kDegree) * cos(declination));
  if (!(fabs(hourAngle) <= 1)) return NAN;
  return 720 - 4 * longitude - equation + 4 * acos(hourAngle) / kDegree;
}

time_t sunset(double latitude, double longitude, time_t now) {
  tm local;
  if (!localtime_r(&now, &local)) return 0;
  local.tm_hour = 12;
  local.tm_min = local.tm_sec = 0;
  local.tm_isdst = -1;
  // The day of the sun that contains the local midday.
  const int64_t day = floor((mktime(&local) + longitude * 240) / 86400);
  double minute = 720 - 4 * longitude;
  for (int i = 0; i < 3; i++) {
    minute = setting(day, minute, latitude, longitude);
    if (isnan(minute)) return 0;
  }
  return day * 86400 + llround(minute * 60);
}

}  // namespace hike
