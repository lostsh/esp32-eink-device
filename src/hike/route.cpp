// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "route.h"

#include <math.h>
#include <stdlib.h>

#include <algorithm>

#include "feeds/text.h"
#include "hal/storage.h"
#include "reader/markup.h"

namespace hike {

static constexpr size_t kBlock = 32 * 1024;  // about 40 ms
static constexpr size_t kMaxName = 120, kMaxNumber = 24;
static constexpr float kStepM = 3;       // closer points are noise, or detail that nobody sees
static constexpr size_t kWindow = 64;    // points between two kept ones
static constexpr float kCoarser = 1.6f;  // two passes: 2 + 3.2 + 5.1 m, for several hundred kilometres
static constexpr float kClimbM = 10;     // smaller climbs are noise, as in gps/engine.cpp
static constexpr float kLoopM = 300;     // between the start and the end
static constexpr float kLeapM = 100000;  // a leap between two points, not a path
static constexpr double kMaxM = 1e7;

void Scale::offset(const LinePoint &from, const LinePoint &to, float &east, float &north) const {
  east = geo::turn(to.longitude - from.longitude) * degree_.eastM;
  north = (to.latitude - from.latitude) * degree_.northM;
}

float Scale::distance(const LinePoint &a, const LinePoint &b) const {
  float east, north;
  offset(a, b, east, north);
  return hypotf(east, north);
}

// --- Route ---

// Keeps the climbs and descents of more than kClimbM, flattens the rest, then adds them up.
static void smooth(std::vector<LinePoint> &points) {
  // Between two turning points, the altitude only goes one way.
  const auto stretch = [&](size_t from, size_t to) {
    const float end = points[to].altitudeM;
    const bool up = end > points[from].altitudeM;
    for (size_t i = from + 1; i < to; i++) {
      const float before = points[i - 1].altitudeM, here = points[i].altitudeM;
      points[i].altitudeM = up ? std::min(end, std::max(before, here)) : std::max(end, std::min(before, here));
    }
  };
  size_t turn = 0, low = 0, high = 0;
  int direction = 0;
  const auto turned = [&](size_t at) {
    if (direction == 0)
      for (size_t i = 0; i < at; i++) points[i].altitudeM = points[at].altitudeM;
    else
      stretch(turn, at);
    turn = at;
  };
  for (size_t i = 0; i < points.size(); i++) {
    const float here = points[i].altitudeM;
    if (here < points[low].altitudeM) low = i;
    if (here > points[high].altitudeM) high = i;
    if (direction <= 0 && here - points[low].altitudeM >= kClimbM) {
      turned(low);
      direction = 1;
      high = i;
    } else if (direction >= 0 && points[high].altitudeM - here >= kClimbM) {
      turned(high);
      direction = -1;
      low = i;
    }
  }
  if (direction) turned(direction > 0 ? high : low);
  for (size_t i = turn + 1; i < points.size(); i++) points[i].altitudeM = points[turn].altitudeM;
  points[0].ascentM = 0;
  for (size_t i = 1; i < points.size(); i++)
    points[i].ascentM = points[i - 1].ascentM + std::max(0.0f, points[i].altitudeM - points[i - 1].altitudeM);
}

void Route::climb(float atM, float &ascentM, float &descentM) const {
  const auto after =
      std::upper_bound(points.begin(), points.end(), atM, [](float at, const LinePoint &p) { return at < p.atM; });
  LinePoint p = after == points.begin() ? points.front() : after[-1];
  if (after != points.begin() && after != points.end()) {
    const float part = (atM - p.atM) / (after->atM - p.atM);
    p.ascentM += part * (after->ascentM - p.ascentM);
    p.altitudeM += part * (after->altitudeM - p.altitudeM);
  }
  ascentM = p.ascentM;
  descentM = std::max(0.0f, p.ascentM - (p.altitudeM - points.front().altitudeM));
}

void Route::reverse() {
  const float total = totalM();
  std::reverse(points.begin(), points.end());
  bool gap = false;
  for (LinePoint &p : points) {
    p.atM = total - p.atM;
    std::swap(p.gap, gap);
  }
  if (hasAltitudes) smooth(points);
}

// --- Builder ---

// Cosines are slow on the board, and there may be 200,000 points.
const Scale &Builder::scale(const LinePoint &here) {
  if (fabs(here.latitude - scale_.latitude) > 0.02) scale_ = Scale(here.latitude);
  return scale_;
}

void Builder::add(double latitude, double longitude, float altitudeM, bool gap) {
  LinePoint p = {latitude, longitude, false, 0, altitudeM, 0};
  gap_ |= gap;
  if (started_) {
    const float step = scale(p).distance(last_, p);
    if (step > kLeapM) gap_ = true;
    if (!gap_ && step < kStepM) return;
    if (!gap_) totalM_ += step;
  }
  p.gap = gap_ && started_;
  p.atM = totalM_;
  gap_ = false;
  started_ = true;
  last_ = p;
  fit(p);
  if (kept_ >= kMaxPoints) thin();
}

void Builder::fit(const LinePoint &point) {
  if (!kept_ || point.gap) {
    flush();
    return keep(point);
  }
  const LinePoint &origin = points_[kept_ - 1];
  Near end = {point, 0, 0};
  scale(point).offset(origin, point, end.east, end.north);
  const float square = end.east * end.east + end.north * end.north;
  const float slope = (point.altitudeM - origin.altitudeM) / std::max(1.0f, point.atM - origin.atM);
  bool close = window_.size() < kWindow;
  for (size_t i = 0; close && i < window_.size(); i++) {
    const Near &w = window_[i];
    const float along = square > 0 ? (w.east * end.east + w.north * end.north) / square : 0;
    const float t = std::min(1.0f, std::max(0.0f, along));
    close = hypotf(w.east - t * end.east, w.north - t * end.north) <= toleranceM_;
    // The top of a hill crossed in a straight line; a known altitude is not replaced by an unknown one.
    const float error = origin.altitudeM + slope * (w.point.atM - origin.atM) - w.point.altitudeM;
    close &= isnan(w.point.altitudeM) || fabsf(error) <= 2 * toleranceM_;
  }
  if (!close) {
    flush();
    scale_.offset(points_[kept_ - 1], point, end.east, end.north);
  }
  window_.push_back(end);
}

void Builder::keep(const LinePoint &point) {
  if (kept_ < points_.size()) {
    points_[kept_] = point;  // from thin()
  } else {
    // Never 16384, the next power of two.
    if (points_.size() == points_.capacity()) points_.reserve(std::min(kMaxPoints + 2, 2 * points_.size() + 64));
    points_.push_back(point);
  }
  kept_++;
}

void Builder::flush() {
  if (window_.empty()) return;
  const LinePoint end = window_.back().point;
  window_.clear();
  keep(end);
}

// Simplifies again, in place: there are never more points kept than read.
void Builder::thin() {
  std::vector<Near> pending;
  pending.swap(window_);
  while (kept_ > kMaxPoints * 3 / 4) {
    toleranceM_ *= kCoarser;
    const size_t count = kept_;
    kept_ = 0;
    for (size_t i = 0; i < count; i++) {
      const LinePoint p = points_[i];
      fit(p);
    }
    flush();
    if (kept_ <= count * 9 / 10) continue;
    // A scribble, or nothing but gaps: half of it rather than no end.
    size_t half = 0;
    bool gap = false;
    for (size_t i = 0; i < kept_; i++) {
      gap |= points_[i].gap;
      if (i % 2 && i + 1 < kept_) continue;
      points_[half] = points_[i];
      points_[half++].gap = gap;
      gap = false;
    }
    kept_ = half;
  }
  points_.resize(kept_);
  for (const Near &n : pending) fit(n.point);
}

bool Builder::finish(Route &out) {
  flush();
  points_.resize(kept_);
  points_.shrink_to_fit();
  std::vector<LinePoint> &points = out.points;
  points.swap(points_);
  if (points.size() < 2 || points.back().atM < 1 || points.back().atM > kMaxM) return false;

  // Unknown altitudes: between their neighbours.
  size_t known = SIZE_MAX, first = SIZE_MAX;
  float low = INFINITY, high = -INFINITY;
  for (size_t i = 0; i < points.size(); i++) {
    const float altitude = points[i].altitudeM;
    if (isnan(altitude)) continue;
    low = std::min(low, altitude);
    high = std::max(high, altitude);
    if (known == SIZE_MAX) {
      first = i;
      for (size_t k = 0; k < i; k++) points[k].altitudeM = altitude;
    } else {
      const LinePoint &from = points[known];
      const float slope = (altitude - from.altitudeM) / std::max(1.0f, points[i].atM - from.atM);
      for (size_t k = known + 1; k < i; k++) points[k].altitudeM = from.altitudeM + slope * (points[k].atM - from.atM);
    }
    known = i;
  }
  // The same altitude everywhere: a site that has none and writes 0.
  out.hasAltitudes = high > low && points[known].atM - points[first].atM >= out.totalM() / 2;
  if (out.hasAltitudes) {
    for (size_t k = known + 1; k < points.size(); k++) points[k].altitudeM = points[known].altitudeM;
    smooth(points);
  } else {
    for (LinePoint &p : points) p.altitudeM = 0;
  }
  out.loop =
      Scale(points.front().latitude).distance(points.front(), points.back()) <= std::min(kLoopM, out.totalM() / 4);
  return true;
}

// --- GPX ---

class Loader::Reader : private reader::Markup::Handler {
 public:
  explicit Reader(const std::string &path) : file(storage::open(path)) {}

  // Same result as Loader::step().
  bool step(const char *&error, Route &route) {
    const size_t size = file->read(block_.get(), kBlock);
    read_ += size;
    markup_.feed(block_.get(), size);
    if (!ended_ && size == kBlock) return false;
    if (!ended_ && read_ < file->size()) {
      error = "Cannot read the file to its end";
      return true;
    }
    flush();
    if (!builder_.finish(route)) error = "No route in this file";
    route.name = feeds::displayable(!name_.empty() ? name_ : title_);
    return true;
  }

  const std::unique_ptr<storage::File> file;

 private:
  void onOpen(const reader::Tag &tag) override {
    if (ended_) return;
    text_.clear();
    listening_ = false;
    if (tag.is("trkpt") || (!isTrack_ && (tag.is("rtept") || tag.is("rpt")))) {  // rpt: Garmin, between two rtept
      flush();
      if (tag.is("trkpt") && !isTrack_) {
        // The file has both: the route is only its outline.
        isTrack_ = true;
        builder_ = Builder();
      }
      hasPoint_ = coordinate(tag.attribute("lat"), 90, latitude_) &&
                  coordinate(tag.attribute("lon"), 180, longitude_) && (latitude_ != 0 || longitude_ != 0);
      altitude_ = NAN;
      inPoint_ = !tag.is("rpt");
    } else if (tag.is("trkseg") || tag.is("rte")) {
      flush();
      gap_ = true;
    } else if (tag.is("wpt") || tag.is("author")) {
      elsewhere_ = true;
    }
    if (tag.is("trk") && !isTrack_) name_.clear();
    if (tag.is("trk") || tag.is("rte")) inTrack_ = true;
    if (tag.is("name")) listening_ = !inPoint_ && !elsewhere_;
    if (tag.is("ele")) listening_ = inPoint_;
  }

  void onClose(const std::string &name) override {
    if (ended_) return;
    if (name == "trkpt" || name == "rtept") {
      flush();
      inPoint_ = false;
    } else if (name == "wpt" || name == "author") {
      elsewhere_ = false;
    } else if (name == "trk" || name == "rte") {
      inTrack_ = false;
    } else if (name == "gpx") {
      ended_ = true;  // a file being recorded has something after it, see gps/gpx.cpp
    } else if (listening_ && name == "ele") {
      char *end;
      const float altitude = strtof(text_.c_str(), &end);
      if (end != text_.c_str() && altitude > -450 && altitude < 9000) altitude_ = altitude;
    } else if (listening_ && name == "name") {
      std::string &to = inTrack_ ? name_ : title_;
      if (to.empty()) to = text_;
    }
    listening_ = false;
  }

  void onText(uint32_t cp) override {
    if (listening_ && text_.size() < (inPoint_ ? kMaxNumber : kMaxName)) reader::appendUtf8(text_, cp);
  }

  static bool coordinate(const std::string &text, double limit, double &out) {
    char *end;
    out = strtod(text.c_str(), &end);
    return end != text.c_str() && fabs(out) <= limit;
  }

  void flush() {
    if (!hasPoint_) return;
    hasPoint_ = false;
    builder_.add(latitude_, longitude_, altitude_, gap_);
    gap_ = false;
  }

  reader::Markup markup_{*this};
  Builder builder_;
  const std::unique_ptr<char[]> block_{new char[kBlock]};
  uint32_t read_ = 0;
  bool isTrack_ = false, inTrack_ = false, inPoint_ = false, elsewhere_ = false, gap_ = false;
  bool ended_ = false;
  bool hasPoint_ = false;  // read, but its altitude may follow
  double latitude_ = 0, longitude_ = 0;
  float altitude_ = 0;
  bool listening_ = false;
  std::string text_, name_, title_;
};

Loader::Loader(const std::string &path) : reader_(new Reader(path)) {}
Loader::~Loader() = default;

bool Loader::step() {
  if (reader_->file) return reader_->step(error, route);
  error = "File not found on the SD card";
  return true;
}

}  // namespace hike
