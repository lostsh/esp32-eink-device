// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Web Mercator, on a sphere as every tile server does.
#include <math.h>

#include <algorithm>

#include "map.h"

namespace map {

static constexpr double kPi = 3.14159265358979323846;
static constexpr double kMaxLatitude = 85.05112878;  // the world is a square
static constexpr double kEquatorM = 40075016.686;

static double worldSize(int zoom) { return ldexp(kTile, zoom); }

Pixel project(double latitude, double longitude, int zoom) {
  const double size = worldSize(zoom);
  const double s = sin(std::max(-kMaxLatitude, std::min(kMaxLatitude, latitude)) * kPi / 180);
  return {(longitude + 180) / 360 * size, (0.5 - log((1 + s) / (1 - s)) / (4 * kPi)) * size};
}

void unproject(const Pixel &pixel, int zoom, double *latitude, double *longitude) {
  const double size = worldSize(zoom);
  *latitude = atan(sinh(kPi * (1 - 2 * pixel.y / size))) * 180 / kPi;
  *longitude = pixel.x / size * 360 - 180;
}

double metresPerPixel(double latitude, int zoom) { return kEquatorM * cos(latitude * kPi / 180) / worldSize(zoom); }

}  // namespace map
