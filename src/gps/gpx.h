// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// GPX 1.1 file that grows and can be read at any moment, even if the power is cut during a write.
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

namespace gps {

struct TrackPoint {
  int32_t latitude = 0, longitude = 0;  // 1e-7 degree
  uint32_t utc = 0;
  float altitudeM = 0;
  uint8_t used = 0;    // satellites, 0 if unknown
  uint8_t hdop10 = 0;  // tenths, 0 if unknown
  bool hasAltitude = false;
  bool gap = false;  // starts a segment
};

class GpxWriter {
 public:
  void begin();  // another track; what was not written is forgotten
  // Continues a file left open by a restart or a power cut. Gives its points, then the next ones follow them.
  // False if it cannot be continued: call begin(), whatever was given.
  bool reopen(const std::string &path, const std::function<void(const TrackPoint &)> &each);
  void add(const TrackPoint &point);
  void close() { closing_ = true; }  // no more points: tidy up once everything is written
  bool busy() const { return !points_.empty() || (closing_ && sealed_); }
  bool step();  // one batch of points; false if the card refused, call again later
  bool failed() const { return failed_; }
  size_t pending() const { return points_.size(); }
  const std::string &path() const { return path_; }  // empty until the file exists

 private:
  bool create();
  bool append();
  bool commit();
  bool check();
  std::string batch(uint32_t offset, bool first, size_t &count, uint32_t &tail) const;

  std::vector<TrackPoint> points_;  // not written yet
  std::string path_;
  uint32_t tail_ = 0, end_ = 0;          // closing tags, end of the file
  uint32_t nextTail_ = 0, nextEnd_ = 0;  // batch written but still hidden, see append()
  size_t hidden_ = 0;                    // its number of points
  bool failed_ = false, closing_ = false, sealed_ = false;
};

}  // namespace gps
