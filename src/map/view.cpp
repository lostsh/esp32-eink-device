// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "view.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <new>

namespace map {

static constexpr size_t kPacked = kTile * kTile / 2;
static constexpr size_t kMaxTiles = 32;  // 1 MB

// Tile containing this pixel; the pixels left of the world are negative.
static int tileOf(int pixel) { return pixel >= 0 ? pixel / kTile : -1 - (-1 - pixel) / kTile; }

// RGB565 color that display::gray4() turns back into this gray.
static constexpr uint16_t color(unsigned gray) {
  return (gray * 17 >> 3) << 11 | (gray * 17 >> 2) << 5 | gray * 17 >> 3;
}
static constexpr uint16_t shown(unsigned gray) { return color(kPanelGrays[gray]); }
static constexpr uint16_t kColors[16] = {shown(0),  shown(1),  shown(2),  shown(3), shown(4),  shown(5),
                                         shown(6),  shown(7),  shown(8),  shown(9), shown(10), shown(11),
                                         shown(12), shown(13), shown(14), shown(15)};

View::View(Map &map, int width, int height)
    : map_(map),
      width_(width),
      height_(height),
      pixels_(new(std::nothrow) uint16_t[width * height]),
      decoded_(new(std::nothrow) uint8_t[kTile * kTile]) {
  // The tiles of a picture must fit together in the cache.
  if (!decoded_ || static_cast<size_t>((width / kTile + 2) * (height / kTile + 2)) > kMaxTiles) pixels_.reset();
  if (pixels_) memset(pixels_.get(), 0xFF, width * height * sizeof(uint16_t));
  tiles_.reserve(kMaxTiles);
}

void View::ask(double centreX, double centreY, int zoom) {
  if (!valid()) return;
  const double world = kTile << zoom;
  next_.zoom = zoom;
  next_.x = static_cast<int>(std::max(0.0, std::min(world, centreX))) - width_ / 2;
  next_.y = static_cast<int>(std::max(0.0, std::min(world, centreY))) - height_ / 2;
  busy_ = true;
}

void View::show(double latitude, double longitude, int zoom) {
  // Try the missing tiles again: the card may be back.
  tiles_.erase(std::remove_if(tiles_.begin(), tiles_.end(), [](const Tile &t) { return !t.grays; }), tiles_.end());
  zoom = std::max(map_.info().minZoom, std::min(map_.info().maxZoom, zoom));
  const Pixel p = project(latitude, longitude, zoom);
  ask(p.x, p.y, zoom);
}

void View::zoom(int zoom) {
  double latitude, longitude;
  centre(&latitude, &longitude);
  show(latitude, longitude, zoom);
}

void View::move(int dx, int dy) { ask(next_.x + width_ / 2 + dx, next_.y + height_ / 2 + dy, next_.zoom); }

void View::centre(double *latitude, double *longitude) const {
  unproject({next_.x + width_ / 2 + 0.5, next_.y + height_ / 2 + 0.5}, next_.zoom, latitude, longitude);
}

Point View::toScreen(double latitude, double longitude) const { return toScreen(project(latitude, longitude, 0)); }

Point View::toScreen(const Pixel &world) const {
  return {static_cast<int>(floor(ldexp(world.x, shown_.zoom))) - shown_.x,
          static_cast<int>(floor(ldexp(world.y, shown_.zoom))) - shown_.y};
}

void View::toPosition(const Point &point, double *latitude, double *longitude) const {
  unproject({shown_.x + point.x + 0.5, shown_.y + point.y + 0.5}, shown_.zoom, latitude, longitude);
}

bool View::step() {
  if (!busy_) return false;
  clock_++;
  // In the usual order of the files, from west to east then from south to north: going back in a file is slow.
  int missingX = -1, missingY = -1;
  const int last = (1 << next_.zoom) - 1;
  for (int x = std::max(0, tileOf(next_.x)); x <= std::min(last, tileOf(next_.x + width_ - 1)); x++) {
    for (int y = std::min(last, tileOf(next_.y + height_ - 1)); y >= std::max(0, tileOf(next_.y)); y--) {
      const auto tile = std::find_if(tiles_.begin(), tiles_.end(),
                                     [&](const Tile &t) { return t.zoom == next_.zoom && t.x == x && t.y == y; });
      if (tile != tiles_.end()) {
        tile->used = clock_;
      } else if (missingX < 0) {
        missingX = x;
        missingY = y;
      }
    }
  }
  if (missingX >= 0) {
    load(missingX, missingY);
    return false;
  }
  compose();
  busy_ = false;
  return true;
}

void View::load(int x, int y) {
  bool found = map_.tile(next_.zoom, x, y, decoded_.get());
  // Otherwise a quarter of the tile of the zoom below, enlarged.
  int half = 0, left = 0, top = 0;
  if (!found && next_.zoom > map_.info().minZoom && map_.tile(next_.zoom - 1, x / 2, y / 2, decoded_.get())) {
    found = true;
    half = 1;
    left = x % 2 * kTile / 2;
    top = y % 2 * kTile / 2;
  }
  std::unique_ptr<uint8_t[]> grays = room();
  if (!found) grays.reset();
  if (grays) {
    uint8_t *out = grays.get();
    for (int row = 0; row < kTile; row++) {
      const uint8_t *in = &decoded_[(top + (row >> half)) * kTile + left];
      for (int i = 0; i < kTile; i += 2) *out++ = (in[i >> half] & 0xF0) | in[(i + 1) >> half] >> 4;
    }
  }
  tiles_.push_back({next_.zoom, x, y, clock_, std::move(grays)});
}

// A free place in the cache and its memory, if needed those of the tiles unused for the longest time.
std::unique_ptr<uint8_t[]> View::room() {
  std::unique_ptr<uint8_t[]> grays;
  for (;;) {
    if (!grays && tiles_.size() < kMaxTiles) grays.reset(new (std::nothrow) uint8_t[kPacked]);
    if (grays && tiles_.size() < kMaxTiles) break;
    const auto oldest =
        std::min_element(tiles_.begin(), tiles_.end(), [](const Tile &a, const Tile &b) { return a.used < b.used; });
    if (oldest == tiles_.end() || oldest->used == clock_) break;  // the others are in this picture
    if (!grays) grays = std::move(oldest->grays);
    tiles_.erase(oldest);
  }
  return grays;
}

void View::compose() {
  memset(pixels_.get(), 0xFF, width_ * height_ * sizeof(uint16_t));
  empty_ = true;
  for (const Tile &t : tiles_) {
    if (t.used != clock_ || !t.grays) continue;
    empty_ = false;
    const int left = t.x * kTile - next_.x, top = t.y * kTile - next_.y;  // of the tile, in the picture
    for (int y = std::max(0, top); y < std::min(height_, top + kTile); y++) {
      const uint8_t *in = &t.grays[(y - top) * kTile / 2];
      uint16_t *out = &pixels_[y * width_];
      for (int x = std::max(0, left); x < std::min(width_, left + kTile); x++) {
        const int i = x - left;
        out[x] = kColors[i % 2 ? in[i / 2] & 15 : in[i / 2] >> 4];
      }
    }
  }
  shown_ = next_;
}

}  // namespace map
