// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>
#include <stdlib.h>

#include "apps.h"
#include "core/app_manager.h"
#include "hal/rtc.h"
#include "ui/ui.h"

namespace apps {
namespace {

class ClockSetup : public App {
 public:
  void onInit(lv_obj_t *root) override {
    if (!rtc::now(&draft_)) {
      draft_ = {};
      draft_.tm_year = kFirstYear - 1900;
      draft_.tm_mday = 1;
      draft_.tm_hour = 12;
    }
    draft_.tm_sec = 0;

    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    static const char *const kNames[kFields] = {"Day", "Month", "Year", "Hour", "Minute"};
    for (int i = 0; i < kFields; i++) addRow(root, i, kNames[i]);

    lv_obj_t *note = ui::label(root, &font_ui_24,
                               "Hold to step by 10. Daylight saving time is automatic. With Wi-Fi, the dashboard "
                               "sets the clock at every update.");
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(note, lv_pct(100));
    lv_obj_t *save = ui::button(
        root, "Save",
        [](lv_event_t *e) {
          if (rtc::set(static_cast<ClockSetup *>(lv_event_get_user_data(e))->draft_)) app_manager::open(settings);
        },
        this);
    lv_obj_set_width(save, lv_pct(100));
    show();
  }

 private:
  enum Field { Day, Month, Year, Hour, Minute, kFields };
  static constexpr int kFirstYear = 2026, kLastYear = 2099;

  void addRow(lv_obj_t *root, int field, const char *name) {
    lv_obj_t *row = ui::box(root);
    lv_obj_set_size(row, lv_pct(100), 84);
    lv_obj_align(ui::label(row, &font_ui_32, name), LV_ALIGN_LEFT_MID, 0, 0);
    // A fixed-width box keeps the value centered between its two buttons.
    lv_obj_t *middle = ui::box(row);
    lv_obj_set_size(middle, 110, 84);
    lv_obj_align(middle, LV_ALIGN_RIGHT_MID, -100, 0);
    values_[field] = ui::label(middle, &font_ui_32, "");
    lv_obj_center(values_[field]);
    addStep(row, field, -1, "-", -210);
    addStep(row, field, 1, "+", 0);
  }

  void addStep(lv_obj_t *row, int field, int step, const char *text, int x) {
    lv_obj_t *b = ui::button(row, text, [](lv_event_t *) {}, this);
    lv_obj_set_size(b, 100, 80);
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, x, 0);
    lv_obj_set_user_data(b, reinterpret_cast<void *>(static_cast<intptr_t>(step * (field + 1))));
    lv_obj_add_event_cb(b, onStep, LV_EVENT_SHORT_CLICKED, this);
    lv_obj_add_event_cb(b, onStep, LV_EVENT_LONG_PRESSED, this);
  }

  static void onStep(lv_event_t *e) {
    const int code = reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)));
    const int step = (code > 0 ? 1 : -1) * (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED ? 10 : 1);
    static_cast<ClockSetup *>(lv_event_get_user_data(e))->change(abs(code) - 1, step);
  }

  int monthDays() const {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = draft_.tm_year % 4 == 0;  // exact from 1901 to 2099
    return kDays[draft_.tm_mon] + (draft_.tm_mon == 1 && leap);
  }

  static int wrap(int value, int first, int count) { return first + ((value - first) % count + count) % count; }

  void change(int field, int step) {
    switch (field) {
      case Day:
        draft_.tm_mday = wrap(draft_.tm_mday + step, 1, monthDays());
        break;
      case Month:
        draft_.tm_mon = wrap(draft_.tm_mon + step, 0, 12);
        break;
      case Year:
        draft_.tm_year = wrap(draft_.tm_year + 1900 + step, kFirstYear, kLastYear - kFirstYear + 1) - 1900;
        break;
      case Hour:
        draft_.tm_hour = wrap(draft_.tm_hour + step, 0, 24);
        break;
      case Minute:
        draft_.tm_min = wrap(draft_.tm_min + step, 0, 60);
        break;
    }
    draft_.tm_mday = LV_MIN(draft_.tm_mday, monthDays());  // January 31, then February
    show();
  }

  void show() {
    const int values[kFields] = {draft_.tm_mday, draft_.tm_mon + 1, draft_.tm_year + 1900, draft_.tm_hour,
                                 draft_.tm_min};
    for (int i = 0; i < kFields; i++) {
      char text[12];
      snprintf(text, sizeof text, "%02d", values[i]);
      ui::setText(values_[i], text);
    }
  }

  tm draft_ = {};
  lv_obj_t *values_[kFields];
};

}  // namespace

const AppInfo clockSetup = {"Clock", nullptr, []() -> App * { return new ClockSetup; }};

}  // namespace apps
