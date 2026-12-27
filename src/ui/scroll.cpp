// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "scroll.h"

#include <algorithm>

#include "ui.h"

namespace ui {

static void arrow(lv_obj_t *parent, int x, int y, const char *icon, bool enabled, lv_event_cb_t action, void *user) {
  lv_obj_t *b = button(parent, icon, action, user);
  lv_obj_set_size(b, kScrollWidth, kScrollWidth);
  lv_obj_set_pos(b, x, y);
  if (enabled) return;
  lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_border_color(b, lv_color_hex(0x888888), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(0x888888), 0);
}

void scroll(lv_obj_t *parent, int x, int y, int height, int first, int shown, int total, lv_event_cb_t up,
            lv_event_cb_t down, void *user) {
  if (shown >= total || total <= 0) return;
  arrow(parent, x, y, LV_SYMBOL_UP, first > 0, up, user);
  arrow(parent, x, y + height - kScrollWidth, LV_SYMBOL_DOWN, first + shown < total, down, user);

  constexpr int kGap = 12, kBar = 14, kShortest = 40;
  const int room = height - 2 * (kScrollWidth + kGap);
  if (room < 2 * kShortest) return;
  const auto bar = [&](int width, int top, int size, int radius) {
    lv_obj_t *o = box(parent);
    lv_obj_set_size(o, width, size);
    lv_obj_set_pos(o, x + (kScrollWidth - width) / 2, y + kScrollWidth + kGap + top);
    lv_obj_set_style_bg_color(o, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
  };
  bar(2, 0, room, 0);
  const int thumb = std::max<int64_t>(kShortest, int64_t{room} * shown / total);
  first = std::min(std::max(first, 0), total - shown);
  bar(kBar, int64_t{room - thumb} * first / (total - shown), thumb, kBar / 2);
}

}  // namespace ui
