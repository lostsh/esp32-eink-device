// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A route in memory, and the reader of GPX files from any site.
#include <memory>
#include <string>
#include <vector>

#include "gps/geo.h"
#include "service.h"

namespace hike {

// Metres to the east and to the north between two points; exact enough up to tens of kilometres from this latitude.
class Scale {
 public:
  explicit Scale(double latitude) : latitude(latitude), degree_(latitude) {}
  void offset(const LinePoint &from, const LinePoint &to, float &east, float &north) const;
  float distance(const LinePoint &a, const LinePoint &b) const;

  double latitude;

 private:
  geo::Degree degree_;
};

struct Route {
  std::string name;
  std::vector<LinePoint> points;  // two at least
  bool hasAltitudes = false, loop = false;

  float totalM() const { return points.back().atM; }
  // Ascent and descent from the start to this distance.
  void climb(float atM, float &ascentM, float &descentM) const;
  void reverse();
};

// Simplifies on the fly, in bounded memory: the points between two kept ones are close to the line that joins them.
class Builder {
 public:
  void add(double latitude, double longitude, float altitudeM, bool gap);  // altitude: NAN if unknown
  // False if there is nothing to follow. No add() after it.
  bool finish(Route &out);

  static constexpr size_t kMaxPoints = 10000;  // 400 KB

 private:
  struct Near {
    LinePoint point;
    float east, north;  // from the last point kept
  };
  void fit(const LinePoint &point);
  void keep(const LinePoint &point);
  void flush();
  void thin();
  const Scale &scale(const LinePoint &here);

  std::vector<LinePoint> points_;
  size_t kept_ = 0;
  std::vector<Near> window_;  // since the last point kept
  float toleranceM_ = 2;
  LinePoint last_ = {};
  bool started_ = false, gap_ = false;
  double totalM_ = 0;
  Scale scale_{0};
};

class Loader {
 public:
  explicit Loader(const std::string &path);
  ~Loader();
  bool step();  // reads a block; true when it is over: see `error`, then `route`

  const char *error = nullptr;
  Route route;

 private:
  class Reader;
  std::unique_ptr<Reader> reader_;
};

}  // namespace hike
