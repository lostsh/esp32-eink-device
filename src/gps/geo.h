// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Distances on the WGS84 ellipsoid, as on a plane: exact enough up to tens of kilometres.
#include <math.h>

namespace geo {

// Metres in one degree of longitude and of latitude, at this latitude.
struct Degree {
  explicit Degree(double latitude) {
    const double a = latitude * (M_PI / 180);
    northM = 111132.954 - 559.822 * cos(2 * a) + 1.175 * cos(4 * a);
    eastM = 111412.84 * cos(a) - 93.5 * cos(3 * a);
  }
  double eastM, northM;
};

// The short way around the Earth.
inline double turn(double longitude) {
  return longitude > 180 ? longitude - 360 : longitude < -180 ? longitude + 360 : longitude;
}

// Metres to the east and to the north, from the first point to the second one.
inline void offset(double latitude1, double longitude1, double latitude2, double longitude2, float &east,
                   float &north) {
  const Degree degree((latitude1 + latitude2) / 2);
  east = turn(longitude2 - longitude1) * degree.eastM;
  north = (latitude2 - latitude1) * degree.northM;
}

}  // namespace geo
