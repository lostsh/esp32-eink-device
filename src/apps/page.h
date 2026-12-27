// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Units, for every app. And what the pages of the GPS app share: elements placed by hand, texts that wait for a
// refresh, drawing.
#include <lvgl.h>
#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

#include "core/app.h"
#include "ui/ui.h"

namespace apps {

constexpr int kMargin = 24, kInner = 540 - 2 * kMargin;
using ui::kHeadHeight, ui::kTabHeight;

// A refresh costs energy and blocks loop(). Values follow at kLookedMs while someone is using the
// device, at kLeftMs afterwards; a touch brings everything up to date.
constexpr uint32_t kCheckMs = 1000;
constexpr uint32_t kLookedMs = 10000, kLeftMs = 60000;
constexpr uint32_t kLeftAfterMs = 60000;
constexpr uint32_t kDoubleTapMs = 1500;  // e-ink answers late: impatient fingers press again
constexpr uint32_t kReleaseMs = 60;      // the finger is up, its click has been handled

std::string format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

struct Quantity {
  std::string value, unit;
  std::string text() const { return value + " " + unit; }
};
Quantity distance(float metres);
// Without digits that change at each step.
Quantity roughly(float metres);
std::string metres(float altitude);
const char *cardinal(float degrees);  // "north-east"
std::string elapsed(uint32_t seconds);
std::string local(time_t t, const char *pattern);
bool deviceTime(time_t *out);

// Bar at the bottom of the app.
enum class Tab { Hike, Track, Position, Time };

class Page : public App {
 protected:
  // True once after each touch, when the finger is up.
  bool released();
  // A button replaced by its opposite at the same place (Start, then Pause) must not answer the second press.
  void acted() { actedAt_ = lv_tick_get(); }
  bool pressedTwice() const { return lv_tick_elaps(actedAt_) < kDoubleTapMs; }

  // Texts are prepared first: a minor change does not deserve a refresh of its own, it waits for another one.
  void put(lv_obj_t *label, const std::string &text, bool minor = false);
  bool worthARefresh() const;
  bool apply();  // true if something changed on screen

  lv_obj_t *text(const lv_font_t *font, const std::string &content, int x, int y, int width = 0);
  lv_obj_t *paragraph(const std::string &content, int y);
  // Single line, never wider than the page.
  lv_obj_t *line(const lv_font_t *font, const std::string &content, int x, int y, int width);
  lv_obj_t *caption(const char *content, int x, int y);
  void rule(int y, int height = 1, int width = kInner);
  // A caption, a big value and its unit on the same baseline.
  struct Field {
    lv_obj_t *caption = nullptr, *value = nullptr, *unit = nullptr;
  };
  Field field(const char *name, int x, int y, const lv_font_t *font, int width = 0);
  void put(const Field &f, const Quantity &q, bool minor = false);
  lv_obj_t *button(const char *label, lv_event_cb_t action, int y, bool primary = false, int x = kMargin,
                   int width = kInner);
  void tabs(Tab active, lv_event_cb_t open);
  static Tab tabOf(lv_event_t *e);  // the one touched
  int bodyHeight() const { return lv_obj_get_height(root_) - kTabHeight; }
  // Page opened from another one, without tabs.
  void head(const std::string &title, lv_event_cb_t back);

  struct Change {
    lv_obj_t *label;
    std::string text;
    bool minor;
  };
  lv_obj_t *root_ = nullptr;
  bool touched_ = false;  // values to update once the finger is up
  uint32_t untouched_ = 0, actedAt_ = 0;
  std::vector<Change> pending_;
};

// In the coordinates of the screen, from a draw event.
void stroke(lv_draw_ctx_t *context, int x1, int y1, int x2, int y2, int width, lv_color_t color = lv_color_black());
void spot(lv_draw_ctx_t *context, int x, int y, bool filled);
void write(lv_draw_ctx_t *context, const std::string &content, int x, int y, int width = 200);

}  // namespace apps
