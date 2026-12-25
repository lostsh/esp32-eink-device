// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpx.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <algorithm>

#include "hal/storage.h"

namespace gps {

static constexpr size_t kBatch = 64;         // points, about 8 KB
static constexpr size_t kMaxPending = 1024;  // 24 KB, more than an hour and a half of walking without a card
static constexpr uint32_t kSector = 512;

// The file ends with kClose + kSeal. Overwriting the closing tags with new points would leave a broken file
// if the power were cut before the end of the write, so a batch goes in two steps:
//   1. append "<?next POINTS </trkseg></trk></gpx><?next ?>": a processing instruction, ignored by readers.
//      FAT records the new size last: the file is either the old one or complete;
//   2. blank everything from the old closing tags to this "<?next ": the points appear. These bytes are
//      in a single sector, which the card writes entirely or not at all.
static const std::string kClose = "</trkseg></trk></gpx>", kSeal = "<?next ?>\n", kOpen = "<?next ";

static std::string blank(size_t size) { return std::string(size - 1, ' ') + '\n'; }

static std::string angle(int32_t v) {
  char s[16];
  const uint32_t a = std::abs(v);
  snprintf(s, sizeof s, "%s%u.%07u", v < 0 ? "-" : "", static_cast<unsigned>(a / 10000000),
           static_cast<unsigned>(a % 10000000));
  return s;
}

static std::string iso(uint32_t utc) {
  const time_t t = utc;
  tm date;
  gmtime_r(&t, &date);
  char s[24];
  strftime(s, sizeof s, "%Y-%m-%dT%H:%M:%SZ", &date);
  return s;
}

static std::string text(const TrackPoint &p) {
  std::string s = "<trkpt lat=\"" + angle(p.latitude) + "\" lon=\"" + angle(p.longitude) + "\">";
  char number[32];
  if (p.hasAltitude) {
    snprintf(number, sizeof number, "<ele>%.1f</ele>", p.altitudeM);
    s += number;
  }
  s += "<time>" + iso(p.utc) + "</time>";  // the schema wants this order: ele, time, sat, hdop
  if (p.used) s += "<sat>" + std::to_string(p.used) + "</sat>";
  if (p.hdop10) {
    snprintf(number, sizeof number, "<hdop>%d.%d</hdop>", p.hdop10 / 10, p.hdop10 % 10);
    s += number;
  }
  return s + "</trkpt>\n";
}

void GpxWriter::begin() { *this = GpxWriter(); }

void GpxWriter::add(const TrackPoint &point) {
  if (points_.size() >= kMaxPending) {
    // No card for a long time: half the detail rather than a hole.
    size_t kept = hidden_;
    bool gap = false;
    for (size_t i = hidden_; i < points_.size(); i++) {
      gap |= points_[i].gap;
      if ((i - hidden_) % 2) continue;
      points_[kept] = points_[i];
      points_[kept++].gap = gap;
      gap = false;
    }
    points_.resize(kept);
  }
  points_.push_back(point);
}

// `offset`: position of the text in the file. `tail`: position of its closing tags.
std::string GpxWriter::batch(uint32_t offset, bool first, size_t &count, uint32_t &tail) const {
  std::string s;
  count = std::min(points_.size(), kBatch);
  for (size_t i = 0; i < count; i++) {
    if (points_[i].gap && !(first && i == 0)) s += "</trkseg><trkseg>\n";
    s += text(points_[i]);
  }
  const uint32_t used = (offset + s.size()) % kSector;
  if (used + kClose.size() + kSeal.size() + kOpen.size() > kSector) s += blank(kSector - used);
  tail = offset + s.size();
  return s + kClose + kSeal;
}

bool GpxWriter::create() {
  const time_t t = points_[0].utc;
  tm local;
  localtime_r(&t, &local);
  char name[40], title[24];
  strftime(name, sizeof name, "/tracks/%Y-%m-%d_%H%M", &local);
  strftime(title, sizeof title, "%Y-%m-%d %H:%M", &local);
  std::string path = std::string(name) + ".gpx";
  for (int i = 2; path == path_ || storage::open(path); i++) {
    if (i == 100) return false;
    path = std::string(name) + "_" + std::to_string(i) + ".gpx";
  }
  const std::string header =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<gpx version=\"1.1\" creator=\"T5 E-Paper S3 Pro\" xmlns=\"http://www.topografix.com/GPX/1/1\""
      " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
      " xsi:schemaLocation=\"http://www.topografix.com/GPX/1/1 http://www.topografix.com/GPX/1/1/gpx.xsd\">\n"
      "<metadata><time>" +
      iso(points_[0].utc) +
      "</time></metadata>\n"
      "<trk><name>" +
      title + "</name><trkseg>\n";
  size_t count;
  uint32_t tail;
  const std::string points = batch(header.size(), true, count, tail);
  if (!storage::write(path, header + points)) return false;
  path_ = path;
  tail_ = tail;
  end_ = header.size() + points.size();
  sealed_ = true;
  points_.erase(points_.begin(), points_.begin() + count);
  return true;
}

bool GpxWriter::append() {
  size_t count;
  const std::string points = kOpen + batch(end_ + kOpen.size(), false, count, nextTail_);
  if (!storage::writeAt(path_, end_, points)) return false;
  nextEnd_ = end_ + points.size();
  hidden_ = count;
  return commit();
}

bool GpxWriter::commit() {
  if (!storage::writeAt(path_, tail_, blank(end_ + kOpen.size() - tail_))) return false;
  tail_ = nextTail_;
  end_ = nextEnd_;
  points_.erase(points_.begin(), points_.begin() + hidden_);
  hidden_ = 0;
  return true;
}

// After a failure: is the file still the one we know? A full card may have kept a part of the last batch.
bool GpxWriter::check() {
  const std::unique_ptr<storage::File> file = storage::open(path_);
  const uint32_t size = file ? file->size() : 0;
  if (size < (hidden_ ? nextEnd_ : end_) || size > end_ + 65536) return false;
  return hidden_ || size == end_ || storage::writeAt(path_, end_, blank(size - end_));
}

bool GpxWriter::step() {
  if (!busy()) return true;
  bool ok;
  if (!path_.empty() && failed_ && !check()) {
    // No card, or another card: the rest goes to a new file.
    if (points_.empty()) {
      sealed_ = false;  // only the final tidying was left
      ok = true;
    } else {
      ok = create();
      if (ok) hidden_ = 0;
    }
  } else if (points_.empty()) {
    ok = storage::writeAt(path_, tail_ + kClose.size(), blank(end_ - tail_ - kClose.size()));
    if (ok) sealed_ = false;
  } else {
    ok = path_.empty() ? create() : hidden_ ? commit() : append();
  }
  failed_ = !ok;
  if (!ok && !path_.empty()) check();
  return ok;
}

}  // namespace gps
