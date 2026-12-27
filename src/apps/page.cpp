// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "page.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>

#include "hal/rtc.h"

namespace apps {

std::string format(const char *fmt, ...) {
  char text[200];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof text, fmt, args);
  va_end(args);
  return text;
}

Quantity distance(float metres) {
  if (metres < 995) return {format("%d", static_cast<int>(metres / 10 + 0.5f) * 10), "m"};
  return {format(metres < 9995 ? "%.2f" : "%.1f", metres / 1000), "km"};
}

Quantity roughly(float metres) {
  if (metres < 995) return distance(metres);
  return {format(metres < 99950 ? "%.1f" : "%.0f", metres / 1000), "km"};
}

// Without the "-0" of printf, at sea level.
std::string metres(float altitude) { return format("%ld", lroundf(altitude)); }

const char *cardinal(float degrees) {
  static const char *const kNames[] = {"north", "north-east", "east", "south-east",
                                       "south", "south-west", "west", "north-west"};
  return kNames[(static_cast<int>(lroundf(degrees / 45)) % 8 + 8) % 8];
}

// Coarser and coarser, to redraw less and less.
std::string elapsed(uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  if (!minutes) return "less than a minute";
  if (minutes < 5) return format("%u min", minutes);
  if (minutes < 60) return format("over %u min", minutes / 5 * 5);
  return format("over %u h", minutes / 60);
}

std::string local(time_t t, const char *pattern) {
  tm parts;
  char text[24] = "";
  if (localtime_r(&t, &parts)) strftime(text, sizeof text, pattern, &parts);
  return text;
}

bool deviceTime(time_t *out) {
  tm now;
  if (!rtc::now(&now)) return false;
  *out = mktime(&now);
  return true;
}

// --- Updates ---

bool Page::released() {
  const uint32_t untouched = lv_disp_get_inactive_time(nullptr);
  if (untouched < untouched_) touched_ = true;
  untouched_ = untouched;
  if (!touched_ || untouched < kReleaseMs) return false;
  touched_ = false;
  return true;
}

void Page::put(lv_obj_t *label, const std::string &text, bool minor) {
  if (label && text != lv_label_get_text(label)) pending_.push_back({label, text, minor});
}

bool Page::worthARefresh() const {
  for (const Change &c : pending_)
    if (!c.minor) return true;
  return false;
}

bool Page::apply() {
  const bool changed = !pending_.empty();
  for (const Change &c : pending_) lv_label_set_text(c.label, c.text.c_str());
  pending_.clear();
  return changed;
}

// --- Elements ---

lv_obj_t *Page::text(const lv_font_t *font, const std::string &content, int x, int y, int width) {
  lv_obj_t *l = ui::label(root_, font, content.c_str());
  if (width) lv_obj_set_width(l, width);
  lv_obj_set_pos(l, x, y);
  return l;
}

lv_obj_t *Page::paragraph(const std::string &content, int y) {
  lv_obj_t *l = text(&font_ui_24, content, kMargin, y, kInner);
  lv_obj_set_style_text_line_space(l, 6, 0);
  return l;
}

lv_obj_t *Page::line(const lv_font_t *font, const std::string &content, int x, int y, int width) {
  lv_obj_t *l = text(font, content, x, y, width);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_height(l, lv_font_get_line_height(font));
  return l;
}

lv_obj_t *Page::caption(const char *content, int x, int y) {
  lv_obj_t *l = text(&font_ui_22, content, x, y);
  lv_obj_set_style_text_color(l, lv_color_hex(0x444444), 0);
  return l;
}

void Page::rule(int y, int height, int width) {
  lv_obj_t *r = ui::box(root_);
  lv_obj_set_size(r, width, height);
  lv_obj_set_pos(r, kMargin, y);
  lv_obj_set_style_bg_color(r, height > 1 ? lv_color_black() : lv_color_hex(0x888888), 0);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
}

Page::Field Page::field(const char *name, int x, int y, const lv_font_t *font, int width) {
  Field f;
  f.caption = caption(name, x, y);
  lv_obj_t *row = ui::box(root_);
  // The fonts leave more or less space above their digits.
  lv_obj_set_pos(row, x, y + (font == &font_digits_72 ? 38 : 24));
  lv_obj_set_size(row, width ? width : 540 - x, lv_font_get_line_height(font) + 10);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_column(row, 8, 0);
  const auto part = [&](const lv_font_t *font) {
    lv_obj_t *l = ui::label(row, font, "");
    lv_obj_set_style_translate_y(l, font->base_line - 10, 0);
    return l;
  };
  f.value = part(font);
  f.unit = part(font == &font_digits_72 ? &font_ui_32 : &font_ui_24);
  return f;
}

void Page::put(const Field &f, const Quantity &q, bool minor) {
  put(f.value, q.value, minor);
  put(f.unit, q.unit, minor);
}

lv_obj_t *Page::button(const char *label, lv_event_cb_t action, int y, bool primary, int x, int width) {
  lv_obj_t *b = ui::button(root_, label, action, this);
  lv_obj_set_width(b, width);
  lv_obj_set_pos(b, x, y);
  if (primary) {
    lv_obj_set_style_bg_color(b, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_white(), 0);
  }
  return b;
}

void Page::tabs(Tab active, lv_event_cb_t open) {
  static const char *const kNames[] = {"Hike", "Track", "Position", "Time"};
  constexpr int kWidth = 540 / 4;
  for (int i = 0; i < 4; i++) {
    const bool shown = i == static_cast<int>(active);
    lv_obj_t *tab = ui::tab(root_, kNames[i], i * kWidth, bodyHeight(), kWidth, shown);
    if (!shown) {
      lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(tab, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
      lv_obj_add_event_cb(tab, open, LV_EVENT_CLICKED, this);
    }
  }
}

Tab Page::tabOf(lv_event_t *e) {
  return static_cast<Tab>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
}

void Page::head(const std::string &title, lv_event_cb_t back) {
  ui::head(root_, title.c_str(), 540 - 90 - kMargin, back, this);
}

// --- Drawing ---

void spot(lv_draw_ctx_t *context, int x, int y, bool filled) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  dsc.bg_color = filled ? lv_color_black() : lv_color_white();
  dsc.border_width = 4;
  dsc.border_color = lv_color_black();
  const lv_area_t area = {static_cast<lv_coord_t>(x - 10), static_cast<lv_coord_t>(y - 10),
                          static_cast<lv_coord_t>(x + 10), static_cast<lv_coord_t>(y + 10)};
  lv_draw_rect(context, &dsc, &area);
}

void stroke(lv_draw_ctx_t *context, int x1, int y1, int x2, int y2, int width, lv_color_t color) {
  lv_draw_line_dsc_t dsc;
  lv_draw_line_dsc_init(&dsc);
  dsc.width = width;
  dsc.color = color;
  dsc.round_start = dsc.round_end = width > 3;
  const lv_point_t a = {static_cast<lv_coord_t>(x1), static_cast<lv_coord_t>(y1)},
                   b = {static_cast<lv_coord_t>(x2), static_cast<lv_coord_t>(y2)};
  lv_draw_line(context, &dsc, &a, &b);
}

void write(lv_draw_ctx_t *context, const std::string &content, int x, int y, int width) {
  lv_draw_label_dsc_t dsc;
  lv_draw_label_dsc_init(&dsc);
  dsc.font = &font_ui_22;
  dsc.color = lv_color_black();
  const lv_area_t area = {static_cast<lv_coord_t>(x), static_cast<lv_coord_t>(y), static_cast<lv_coord_t>(x + width),
                          static_cast<lv_coord_t>(y + 28)};
  lv_draw_label(context, &dsc, &area, content.c_str(), nullptr);
}

}  // namespace apps
