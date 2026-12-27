// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "core/app_manager.h"
#include "hal/hal.h"
#include "hal/rtc.h"

namespace ui {

static constexpr int kBarHeight = 84;
static constexpr uint32_t kBatteryPeriodMs = 60000;
static constexpr uint32_t kClockIdleMs = 5 * 60000;
static lv_obj_t *batteryLabel;
static lv_obj_t *clockLabel;
static lv_obj_t *titleLabel;
static lv_obj_t *asleepLabel;
static lv_obj_t *backIcon;
static uint32_t batteryAt;

lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, const char *text) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_black(), 0);
  lv_label_set_text(l, text);
  return l;
}

lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t onClick, void *user) {
  lv_obj_t *b = box(parent);
  lv_obj_set_height(b, 76);
  lv_obj_set_style_border_width(b, 3, 0);
  lv_obj_set_style_border_color(b, lv_color_black(), 0);
  lv_obj_set_style_radius(b, 12, 0);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, onClick, LV_EVENT_CLICKED, user);
  lv_obj_center(label(b, &font_ui_32, text));
  return b;
}

lv_obj_t *tab(lv_obj_t *parent, const char *name, int x, int y, int width, bool active) {
  lv_obj_t *t = box(parent);
  lv_obj_set_size(t, width, kTabHeight);
  lv_obj_set_pos(t, x, y);
  lv_obj_set_style_border_width(t, 3, 0);
  lv_obj_set_style_border_side(t, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(t, lv_color_black(), 0);
  lv_obj_set_style_bg_color(t, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(t, active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  lv_obj_t *l = label(t, &font_ui_24, name);
  if (active) lv_obj_set_style_text_color(l, lv_color_white(), 0);
  lv_obj_center(l);
  return t;
}

void head(lv_obj_t *parent, const char *title, int width, lv_event_cb_t back, void *user) {
  constexpr int kArrowWidth = 90;
  lv_obj_t *b = box(parent);
  lv_obj_set_size(b, kArrowWidth, kHeadHeight);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, back, LV_EVENT_CLICKED, user);
  lv_obj_center(label(b, &font_ui_32, LV_SYMBOL_LEFT));
  lv_obj_t *l = label(parent, &font_ui_32, title);
  const int height = lv_font_get_line_height(&font_ui_32);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_size(l, width, height);
  lv_obj_set_pos(l, kArrowWidth, (kHeadHeight - height) / 2);
}

void setText(lv_obj_t *l, const char *text) {
  if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
}

// The time takes advantage of refreshes requested by something else and causes none, except a
// single one to disappear once nobody touches the screen any more: no time beats a wrong time.
static void showClock() {
  char text[8] = "";
  tm now;
  if (rtc::now(&now)) strftime(text, sizeof text, "%H:%M", &now);
  setText(clockLabel, text);
}

static bool idle() { return lv_disp_get_inactive_time(nullptr) >= kClockIdleMs; }

// Replaces LVGL's render timer: last moment when the time can join a refresh.
static void onRefresh(lv_timer_t *timer) {
  if (clockLabel && lv_disp_get_default()->inv_p && !idle()) showClock();
  _lv_disp_refr_timer(timer);
}

void styleScreen(lv_obj_t *screen) {
  lv_obj_remove_style_all(screen);
  lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  lv_timer_set_cb(lv_disp_get_default()->refr_timer, onRefresh);
}

static void refreshBattery() {
  batteryAt = lv_tick_get();
  const hal::Battery b = hal::battery();
  char text[24] = "";
  if (b.valid) snprintf(text, sizeof text, "%s%d %%", b.milliamps > 0 ? LV_SYMBOL_CHARGE " " : "", b.percent);
  setText(batteryLabel, text);
}

lv_obj_t *buildFrame(lv_obj_t *screen, const char *title, bool backButton) {
  lv_obj_t *bar = box(screen);
  lv_obj_set_size(bar, lv_pct(100), kBarHeight);
  lv_obj_set_style_border_width(bar, 3, 0);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(bar, lv_color_black(), 0);

  backIcon = nullptr;
  if (backButton) {
    lv_obj_t *back = box(bar);
    lv_obj_set_size(back, 90, kBarHeight);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, [](lv_event_t *) { app_manager::goHome(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_center(backIcon = label(back, &font_ui_32, LV_SYMBOL_LEFT));
  }
  lv_obj_align(titleLabel = label(bar, &font_ui_32, title), LV_ALIGN_CENTER, 0, 0);
  asleepLabel = nullptr;
  batteryLabel = label(bar, &font_ui_24, "");
  lv_obj_align(batteryLabel, LV_ALIGN_RIGHT_MID, -20, 0);
  refreshBattery();
  clockLabel = label(bar, &font_ui_24, "");
  lv_obj_align(clockLabel, LV_ALIGN_LEFT_MID, backButton ? 90 : 20, 0);
  showClock();

  lv_obj_t *content = box(screen);
  lv_obj_set_pos(content, 0, kBarHeight);
  lv_obj_set_size(content, lv_pct(100), lv_obj_get_height(screen) - kBarHeight);
  return content;
}

lv_obj_t *buildFullScreen(lv_obj_t *screen) {
  batteryLabel = clockLabel = titleLabel = asleepLabel = nullptr;
  lv_obj_t *content = box(screen);
  lv_obj_set_size(content, lv_pct(100), lv_pct(100));
  return content;
}

void updateFrame() {
  if (batteryLabel && lv_tick_elaps(batteryAt) >= kBatteryPeriodMs) refreshBattery();
  if (clockLabel && idle()) setText(clockLabel, "");
}

void showAsleep(bool asleep) {
  if (!titleLabel || asleep == (asleepLabel != nullptr)) return;
  if (asleep) {
    asleepLabel = label(lv_obj_get_parent(titleLabel), &font_ui_24, "Press the side button");
    lv_obj_align(asleepLabel, LV_ALIGN_LEFT_MID, 20, 0);
  } else {
    lv_obj_del(asleepLabel);
    asleepLabel = nullptr;
  }
  const auto hide = asleep ? lv_obj_add_flag : lv_obj_clear_flag;
  hide(titleLabel, LV_OBJ_FLAG_HIDDEN);
  hide(clockLabel, LV_OBJ_FLAG_HIDDEN);
  if (backIcon) hide(backIcon, LV_OBJ_FLAG_HIDDEN);
}

}  // namespace ui
