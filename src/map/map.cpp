// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "map.h"

#include <math.h>
#include <stdlib.h>

#include <algorithm>
#include <new>

#include "database.h"
#include "feeds/text.h"
#include "png.h"

namespace map {

static constexpr int kMaxZoom = 22;
static constexpr size_t kMaxName = 100, kMaxText = 500;

namespace {

class MbTiles : public Map {
 public:
  explicit MbTiles(std::unique_ptr<Database> db)
      : db_(std::move(db)),
        tile_(*db_, "SELECT tile_data FROM tiles WHERE zoom_level = ?1 AND tile_column = ?2 AND tile_row = ?3") {}

  const char *begin();  // nullptr if the map is usable, otherwise the reason

  const Info &info() const override { return info_; }
  bool tile(int zoom, int x, int y, uint8_t *gray) override;
  std::vector<Place> places(double latitude, double longitude, size_t max, bool water) override;

 private:
  void readMetadata();
  void guessBounds();

  std::unique_ptr<Database> db_;
  Query tile_;
  PngDecoder png_;
  Info info_;
};

const char *MbTiles::begin() {
  if (!png_.valid()) return kNoMemory;
  if (!tile_.valid()) return db_->error();
  readMetadata();

  // The zooms come from the tiles: the metadata may be missing or wrong.
  info_.minZoom = -1;
  Query sample(*db_, "SELECT tile_data FROM tiles WHERE zoom_level = ?1 LIMIT 1");
  const std::unique_ptr<uint8_t[]> gray(new (std::nothrow) uint8_t[kTile * kTile]);
  if (!gray) return kNoMemory;
  Png picture = Png::Ok;
  for (int zoom = 0; zoom <= kMaxZoom; zoom++) {
    sample.start({zoom});
    if (sample.row()) {
      if (info_.minZoom < 0) info_.minZoom = zoom;
      info_.maxZoom = zoom;
      size_t size;
      const uint8_t *data = sample.blob(0, &size);
      picture = png_.decode(data, size, gray.get());
    } else if (sample.failed()) {
      return db_->error();
    }
    sample.stop();
  }
  if (info_.minZoom < 0) return "This map is empty";
  switch (picture) {
    case Png::OtherFormat:
    case Png::Unsupported:
      return "The pictures of this map are not PNG: prepare it with make_map.py";
    case Png::OtherSize:
      return "The tiles of this map are not 256 x 256: prepare it with make_map.py";
    default:
      break;
  }
  if (info_.west >= info_.east) guessBounds();
  return nullptr;
}

void MbTiles::readMetadata() {
  Query query(*db_, "SELECT name, value FROM metadata");
  query.start();
  while (query.row()) {
    const std::string name = query.text(0, kMaxName), value = query.text(1, kMaxText);
    if (name == "attribution") {
      info_.attribution = feeds::displayable(value);
    } else if (name == "bounds") {
      double v[4];
      const char *at = value.c_str();
      bool ok = true;
      for (double &number : v) {
        char *end;
        number = strtod(at, &end);
        ok = ok && end != at && fabs(number) <= 180;  // false for NaN too
        at = *end == ',' ? end + 1 : end;
      }
      if (ok && v[0] < v[2] && v[1] < v[3]) {
        info_.west = v[0];
        info_.south = v[1];
        info_.east = v[2];
        info_.north = v[3];
      }
    }
  }
}

// From the tiles of the smallest zoom, the fewest.
void MbTiles::guessBounds() {
  const int zoom = info_.minZoom, last = (1 << zoom) - 1;
  int left = 0, right = last, bottom = 0, top = last;
  Query query(
      *db_, "SELECT min(tile_column), max(tile_column), min(tile_row), max(tile_row) FROM tiles WHERE zoom_level = ?1");
  query.start({zoom});
  if (query.row()) {
    left = std::max(0, query.integer(0));
    right = std::min(last, query.integer(1));
    bottom = std::max(0, query.integer(2));
    top = std::min(last, query.integer(3));
  }
  unproject({1.0 * left * kTile, 1.0 * (last - top) * kTile}, zoom, &info_.north, &info_.west);
  unproject({(right + 1.0) * kTile, (last - bottom + 1.0) * kTile}, zoom, &info_.south, &info_.east);
}

bool MbTiles::tile(int zoom, int x, int y, uint8_t *gray) {
  if (zoom < info_.minZoom || zoom > info_.maxZoom || x < 0 || y < 0 || x >> zoom || y >> zoom) return false;
  tile_.start({zoom, x, (1 << zoom) - 1 - y});
  bool ok = false;
  if (tile_.row()) {
    size_t size;
    const uint8_t *data = tile_.blob(0, &size);
    ok = png_.decode(data, size, gray) == Png::Ok;
  }
  tile_.stop();
  return ok;
}

std::vector<Place> MbTiles::places(double latitude, double longitude, size_t max, bool water) {
  struct Near {
    double distance;
    Place place;
  };
  std::vector<Near> nearest;
  const double narrow = cos(latitude * M_PI / 180);
  Query query(*db_,
              "SELECT lat, lon, kind, name, ele, note FROM places WHERE lat IS NOT NULL AND lon IS NOT NULL AND (kind "
              "IS 'water') = ?1");
  query.start({water});
  while (max > 0 && query.row()) {
    const double lat = query.number(0), lon = query.number(1);
    if (!(fabs(lat) <= 90 && fabs(lon) <= 180)) continue;
    const double distance = hypot(lat - latitude, (lon - longitude) * narrow);
    if (nearest.size() == max) {
      if (distance >= nearest.back().distance) continue;
      nearest.pop_back();
    }
    const std::string kind = query.text(2, kMaxName);
    Place place;
    place.kind = kind == "hut"       ? Kind::Hut
                 : kind == "shelter" ? Kind::Shelter
                 : kind == "water"   ? Kind::Water
                                     : Kind::Other;
    place.latitude = lat;
    place.longitude = lon;
    place.name = feeds::displayable(query.text(3, kMaxName));
    place.altitudeM = query.integer(4);
    place.note = feeds::displayable(query.text(5, kMaxText));
    const auto after = std::upper_bound(nearest.begin(), nearest.end(), distance,
                                        [](double d, const Near &n) { return d < n.distance; });
    nearest.insert(after, {distance, std::move(place)});
  }
  std::vector<Place> places;
  places.reserve(nearest.size());
  for (Near &n : nearest) places.push_back(std::move(n.place));
  return places;
}

}  // namespace

std::unique_ptr<Map> open(const std::string &path, const char **error) {
  std::unique_ptr<Database> db = Database::open(path, error);
  if (!db) return nullptr;
  std::unique_ptr<MbTiles> map(new MbTiles(std::move(db)));
  *error = map->begin();
  if (*error) map.reset();
  return map;
}

}  // namespace map
