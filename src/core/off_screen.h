// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>

// Full screen image shown while the device is off or sleeping: /poweroff.bmp from the SD card if it is
// suitable (540x960, 24-bit, uncompressed), otherwise the one chosen in the settings.
// Must outlive the LVGL object it creates in `parent`.
class OffPicture {
 public:
  explicit OffPicture(lv_obj_t *parent);
  ~OffPicture();
  OffPicture(const OffPicture &) = delete;
  OffPicture &operator=(const OffPicture &) = delete;

 private:
  uint8_t *const custom_;
  lv_img_dsc_t image_ = {};
};

// White strip at the bottom of the image.
lv_obj_t *offBanner(lv_obj_t *parent, int height);

// Shows the image before a power-off. `note`: short text added at the bottom, or nullptr.
void showOffScreen(const char *note);
