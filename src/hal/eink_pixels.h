// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>
#include <stdint.h>

namespace display {

static constexpr int kPanelWidth = 960, kPanelHeight = 540;  // panel seen in landscape

// Nibble written by epd_draw_pixel() for this color.
inline uint8_t gray4(lv_color_t c) {
  if (c.full == 0xFFFF) return 0xF;
  if (c.full == 0) return 0;
  return lv_color_brightness(c) >> 4;
}

// Equivalent to epd_draw_pixel() on every point with EPD_ROT_INVERTED_PORTRAIT (checked in
// sim/test_reader.cpp), without recomputing the rotation each time: (x, y) goes to column y of
// row 539 - x, two neighbors in y sharing a byte, even y in the low nibble.
inline void blitInvertedPortrait(const lv_area_t &area, const lv_color_t *px, uint8_t *framebuffer) {
  static constexpr int kStride = kPanelWidth / 2;
  const int width = area.x2 - area.x1 + 1;
  uint8_t *const line = framebuffer + (kPanelHeight - 1 - area.x1) * kStride;
  for (int y = area.y1; y <= area.y2;) {
    uint8_t *out = line + y / 2;
    if (y % 2 == 0 && y < area.y2) {
      for (int i = 0; i < width; i++, out -= kStride) *out = gray4(px[i + width]) << 4 | gray4(px[i]);
      px += 2 * width;
      y += 2;
    } else {
      const int shift = y % 2 ? 4 : 0;
      for (int i = 0; i < width; i++, out -= kStride) *out = (*out & (0xF0 >> shift)) | gray4(px[i]) << shift;
      px += width;
      y++;
    }
  }
}

}  // namespace display
