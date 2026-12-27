// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Draws a map into a picture of the size of the screen area, one tile per step.
//
// What the interface does:
//   map::View view(*map, 540, 560);             // the map must outlive the view
//   view.show(latitude, longitude, zoom);       // or move(), zoom(): asks for another picture
//   while busy() call step() from tick(), once per loop()
//   when step() returns true, the picture has just changed: invalidate the image, once.
// Until then pixels() and toScreen() still describe the previous picture, together: LVGL may redraw it at any time.
//
// pixels() is width x height in RGB565, for LVGL without a copy:
//   lv_img_dsc_t dsc = {};
//   dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
//   dsc.header.w = view.width();
//   dsc.header.h = view.height();
//   dsc.data_size = view.width() * view.height() * 2;
//   dsc.data = reinterpret_cast<const uint8_t *>(view.pixels());
// It never moves, and it is white before the first picture. Delete the LVGL image before the view.
// The route, the track and the position are drawn over it by the interface, in LV_EVENT_DRAW_MAIN_END.
#include <stdint.h>

#include <memory>
#include <vector>

#include "map.h"

namespace map {

// The panel shows the middle grays lighter than a computer does: the ESP32-S3 driver of epdiy gives the same length to
// all the phases of the waveform, which was made for short ones first. Without this, the contour lines fade away.
constexpr uint8_t kPanelGrays[16] = {0, 0, 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 14, 15};  // power 1.5

struct Point {
  int x = 0, y = 0;
};

class View {
 public:
  View(Map &map, int width, int height);
  bool valid() const { return pixels_ != nullptr; }  // false: not enough memory

  // The zoom is limited to those of the map.
  void show(double latitude, double longitude, int zoom);
  void zoom(int zoom);        // same centre
  void move(int dx, int dy);  // in pixels, positive towards the east and the south
  bool step();                // reads one tile at most; true when the picture has just changed
  bool busy() const { return busy_; }

  // The centre and the zoom last asked for.
  void centre(double *latitude, double *longitude) const;
  int zoom() const { return next_.zoom; }

  // The picture shown.
  const uint16_t *pixels() const { return pixels_.get(); }
  int width() const { return width_; }
  int height() const { return height_; }
  int shownZoom() const { return shown_.zoom; }
  bool empty() const { return empty_; }  // the file has nothing here
  // From the top left corner of the picture, possibly outside of it.
  Point toScreen(double latitude, double longitude) const;
  // Without trigonometry, for a line of thousands of points: `world` is project(latitude, longitude, 0), kept.
  Point toScreen(const Pixel &world) const;
  void toPosition(const Point &point, double *latitude, double *longitude) const;

 private:
  // Top left corner, in pixels of the world.
  struct Frame {
    int zoom = 0, x = 0, y = 0;
  };
  struct Tile {
    int zoom, x, y;
    uint32_t used;
    std::unique_ptr<uint8_t[]> grays;  // 16 grays, two pixels per byte like the panel; empty if not in the file
  };

  void ask(double centreX, double centreY, int zoom);
  void load(int x, int y);
  std::unique_ptr<uint8_t[]> room();
  void compose();

  Map &map_;
  const int width_, height_;
  std::unique_ptr<uint16_t[]> pixels_;
  std::unique_ptr<uint8_t[]> decoded_;
  std::vector<Tile> tiles_;  // cache
  Frame shown_, next_;
  uint32_t clock_ = 0;  // steps
  bool busy_ = false, empty_ = true;
};

}  // namespace map
