// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Offline map: one raster .mbtiles file (SQLite) of /maps, prepared on a PC by tools/make_map.py.
// Not with Arduino.h, whose map() function has the same name as this namespace.
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

namespace map {

constexpr int kTile = 256;  // pixels, Web Mercator, y going down (the file counts it upwards)

struct Info {
  std::string attribution;
  int minZoom = 0, maxZoom = 0;
  double west = 0, south = 0, east = 0, north = 0;  // degrees
};

// Hut, shelter, water… from the optional "places" table that make_map.py adds:
// CREATE TABLE places (kind TEXT, name TEXT, lat REAL, lon REAL, ele INTEGER, note TEXT)
enum class Kind : uint8_t { Hut, Shelter, Water, Other };  // "hut", "shelter", "water", anything else
struct Place {
  Kind kind = Kind::Other;
  std::string name, note;
  double latitude = 0, longitude = 0;
  int altitudeM = 0;  // 0 if unknown
};

class Map {
 public:
  virtual ~Map() = default;
  virtual const Info &info() const = 0;
  // 256 x 256 grays, one byte each. False if the tile is missing or cannot be read.
  virtual bool tile(int zoom, int x, int y, uint8_t *gray) = 0;
  // The closest ones first, at most `max`: only the water points, or everything else.
  virtual std::vector<Place> places(double latitude, double longitude, size_t max, bool water) = 0;
};

// nullptr if the file is not a usable map: `error` then says why, in words for the user. Two maps at most at a time.
// The texts of the file are cut to 500 bytes and to the characters of the fonts.
// From tick() rather than from an LVGL event: SQLite uses up to 5 KB of stack, 9 with a hostile file.
std::unique_ptr<Map> open(const std::string &path, const char **error);

// Position in pixels in the whole world at this zoom.
struct Pixel {
  double x = 0, y = 0;
};
Pixel project(double latitude, double longitude, int zoom);
void unproject(const Pixel &pixel, int zoom, double *latitude, double *longitude);
double metresPerPixel(double latitude, int zoom);

}  // namespace map
