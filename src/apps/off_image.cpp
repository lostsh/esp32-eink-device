// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <memory>

#include "apps.h"
#include "hal/power.h"
#include "hal/storage.h"
#include "ui/ui.h"

namespace apps {
namespace {

// Thumbnails at one third: 180x320.
constexpr int kScale = 3, kWidth = 540 / kScale, kHeight = 960 / kScale, kPalette = 64;
constexpr int kStride = kWidth / 2;

class OffImage : public App {
 public:
  void onInit(lv_obj_t *root) override {
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
    for (int i = 0; i < power::kOffImages; i++) addTile(root, i);
    lv_obj_t *note = ui::label(root, &font_ui_24,
                               storage::open("/poweroff.bmp") ? "poweroff.bmp on the SD card takes precedence."
                                                              : "Shown while the device is off or sleeping.");
    lv_obj_set_width(note, lv_pct(100));
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
    showChoice();
  }

 private:
  void addTile(lv_obj_t *root, int index) {
    lv_obj_t *tile = tiles_[index] = ui::box(root);
    lv_obj_set_size(tile, kWidth + 28, kHeight + 28);
    lv_obj_set_style_border_color(tile, lv_color_black(), 0);
    lv_obj_set_style_radius(tile, 8, 0);
    lv_obj_set_user_data(tile, reinterpret_cast<void *>(static_cast<intptr_t>(index)));
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile, onChoose, LV_EVENT_CLICKED, this);

    pixels_[index].reset(new uint8_t[kPalette + kStride * kHeight]);
    shrink(power::offImage(index), pixels_[index].get());
    lv_img_dsc_t &image = images_[index];
    image.header.cf = LV_IMG_CF_INDEXED_4BIT;
    image.header.w = kWidth;
    image.header.h = kHeight;
    image.data_size = kPalette + kStride * kHeight;
    image.data = pixels_[index].get();
    lv_obj_t *picture = lv_img_create(tile);
    lv_img_set_src(picture, &image);
    lv_obj_center(picture);
  }

  static void shrink(const uint8_t *from, uint8_t *to) {
    for (int i = 0; i < kPalette; i++) *to++ = *from++;
    for (int y = 0; y < kHeight; y++) {
      for (int x = 0; x < kWidth; x++) {
        int sum = 0;
        for (int j = 0; j < kScale; j++) {
          for (int i = 0; i < kScale; i++) {
            const int at = x * kScale + i;
            const uint8_t pair = from[(y * kScale + j) * 270 + at / 2];
            sum += at & 1 ? pair & 15 : pair >> 4;
          }
        }
        const uint8_t level = (sum + kScale * kScale / 2) / (kScale * kScale);
        uint8_t &out = to[y * kStride + x / 2];
        out = x & 1 ? out | level : level << 4;
      }
    }
  }

  void showChoice() {
    for (int i = 0; i < power::kOffImages; i++)
      lv_obj_set_style_border_width(tiles_[i], i == power::offImageChoice() ? 8 : 1, 0);
  }

  static void onChoose(lv_event_t *e) {
    power::setOffImageChoice(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
    static_cast<OffImage *>(lv_event_get_user_data(e))->showChoice();
  }

  lv_obj_t *tiles_[power::kOffImages];
  lv_img_dsc_t images_[power::kOffImages] = {};
  std::unique_ptr<uint8_t[]> pixels_[power::kOffImages];
};

}  // namespace

const AppInfo offImage = {"Image", nullptr, []() -> App * { return new OffImage; }};

}  // namespace apps
