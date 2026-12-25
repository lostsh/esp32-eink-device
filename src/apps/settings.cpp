// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdarg.h>
#include <stdio.h>

#include "apps.h"
#include "core/app_manager.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "hal/rtc.h"
#include "ui/ui.h"

namespace apps {
namespace {

class Settings : public App {
 public:
  void onInit(lv_obj_t *root) override {
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, 0);

    const hal::Status &s = hal::status();
    battery_ = row(root, "Battery");
    clock_ = row(root, "Clock");
    sleep_ = row(root, "Sleep");
    wakes_ = row(root, "Wake-ups");
    radio_ = row(root, "LoRa 869.618 MHz");
    set(radio_, "%s", s.radio ? "listening" : hal::radioWanted() ? "missing" : "off");
    lv_obj_t *sd = row(root, "SD card");
    if (s.sd)
      set(sd, "%u MB", static_cast<unsigned>(s.sdSizeMb));
    else
      set(sd, "missing");
    set(row(root, "Touch, charger"), "%s, %s", s.touch ? s.touch : "missing", s.charger ? "OK" : "missing");
    memory_ = row(root, "Free memory");
    test_ = row(root, "SPI bus test");
    set(test_, "%s", s.sd && s.radio ? "tap to run" : "needs SD and LoRa");
    lv_obj_t *test = lv_obj_get_parent(test_);
    lv_obj_add_flag(test, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(test, [](lv_event_t *) { hal::startBusTest(); }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *spacer = ui::box(root);
    lv_obj_set_width(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *grid = ui::box(root);
    lv_obj_set_size(grid, lv_pct(100), 4 * 76 + 3 * 12);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 12, 0);
    lv_obj_set_style_pad_column(grid, 12, 0);
    light_ = button(grid, onLight);
    autoSleep_ = button(grid, onAutoSleep);
    autoOff_ = button(grid, onAutoOff);
    set(button(grid, onClean), "Clean screen");
    set(button(grid, [](lv_event_t *) { app_manager::open(radioPower); }), "Radio: %s…",
        hal::radioWanted() ? "on" : "off");
    set(button(grid, [](lv_event_t *) { app_manager::open(offImage); }), "Off image…");
    set(button(grid, [](lv_event_t *) { app_manager::open(clockSetup); }), "Set clock…");
    set(button(grid, [](lv_event_t *) { app_manager::open(powerOff); }), "Power off…");
    showChoices();
    refresh();
  }

  void onUpdate() override {
    // The test updates its result as soon as it changes; the rest follows a slow pace, and only
    // while someone is looking: a screen left open is not redrawn.
    showTest();
    if (lv_tick_elaps(refreshedAt_) >= 30000 && lv_disp_get_inactive_time(nullptr) < 60000) refresh();
  }

 private:
  static lv_obj_t *row(lv_obj_t *root, const char *name) {
    lv_obj_t *line = ui::box(root);
    lv_obj_set_size(line, lv_pct(100), 50);
    lv_obj_align(ui::label(line, &font_ui_24, name), LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *value = ui::label(line, &font_ui_24, "");
    lv_obj_align(value, LV_ALIGN_RIGHT_MID, 0, 0);
    return value;
  }

  // Two buttons per row. Returns the label.
  lv_obj_t *button(lv_obj_t *grid, lv_event_cb_t onClick) {
    lv_obj_t *b = ui::button(grid, "", onClick, this);
    lv_obj_set_width(b, 240);
    lv_obj_t *text = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(text, &font_ui_24, 0);
    return text;
  }

  static void set(lv_obj_t *label, const char *fmt, ...) {
    char text[64];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    ui::setText(label, text);
  }

  void refresh() {
    refreshedAt_ = lv_tick_get();
    const hal::Battery b = hal::battery();
    if (b.valid)
      set(battery_, "%d %%, %d mV, %+d mA", b.percent, b.millivolts, b.milliamps);
    else
      set(battery_, "gauge missing");

    tm now;
    char text[32] = "not set yet";
    if (rtc::now(&now)) strftime(text, sizeof text, "%d %b %Y", &now);
    set(clock_, "%s", hal::status().rtc ? text : "missing");

    const power::Stats p = power::stats();
    if (p.blocked)
      set(sleep_, "%s", p.blocked);
    else
      set(sleep_, "%u %% of the time", static_cast<unsigned>(p.uptimeS ? uint64_t{p.asleepS} * 100 / p.uptimeS : 0));
    set(wakes_, "screen %u, radio %u", static_cast<unsigned>(p.touch), static_cast<unsigned>(p.radio));

    if (hal::status().radio) {
      const hal::RadioStats r = hal::radioStats();
      if (r.packets)
        set(radio_, "%u packets, %d dBm", static_cast<unsigned>(r.packets), static_cast<int>(r.rssi));
      else
        set(radio_, "listening, 0 packets");
    }
    set(memory_, "%u KB + %u KB PSRAM", static_cast<unsigned>(hal::freeHeap() / 1024),
        static_cast<unsigned>(hal::freePsram() / 1024));
  }

  void showTest() {
    const hal::BusTest t = hal::busTest();
    if (t.state == shown_) return;
    shown_ = t.state;
    switch (t.state) {
      case hal::BusTest::Idle:
        return;
      case hal::BusTest::Running:
        set(test_, "running…");
        return;
      case hal::BusTest::Passed:
        set(test_, "OK, %u radio cmds, %u ms", static_cast<unsigned>(t.radioOps), static_cast<unsigned>(t.millis));
        return;
      case hal::BusTest::Failed:
        set(test_, "FAILED: SD %u, radio %u", static_cast<unsigned>(t.sdErrors), static_cast<unsigned>(t.radioErrors));
        return;
    }
  }

  void showChoices() {
    static const char *const kLight[] = {"off", "low", "medium", "high"};
    set(light_, "Light: %s", kLight[hal::backlight()]);
    set(autoSleep_, "Auto sleep: %s", power::autoSleep() ? "on" : "off");
    lv_obj_set_style_text_align(autoOff_, LV_TEXT_ALIGN_CENTER, 0);
    const char *paused = power::autoOffPaused();
    if (!power::autoOffHours())
      set(autoOff_, "Auto off: never");
    else if (paused)
      set(autoOff_, "Auto off: %d h\npaused (%s)", power::autoOffHours(), paused);
    else
      set(autoOff_, "Auto off: %d h", power::autoOffHours());
  }

  static Settings *self(lv_event_t *e) { return static_cast<Settings *>(lv_event_get_user_data(e)); }

  static void onLight(lv_event_t *e) {
    hal::setBacklight((hal::backlight() + 1) % 4);
    self(e)->showChoices();
  }

  static void onAutoSleep(lv_event_t *e) {
    power::setAutoSleep(!power::autoSleep());
    self(e)->showChoices();
  }

  static void onAutoOff(lv_event_t *e) {
    static constexpr int kHours[] = {0, 2, 8, 24};
    int next = 0;
    for (int i = 0; i < 3; i++)
      if (kHours[i] == power::autoOffHours()) next = kHours[i + 1];
    power::setAutoOffHours(next);
    self(e)->showChoices();
  }

  static void onClean(lv_event_t *) {
    hal::requestCleanRefresh();
    lv_obj_invalidate(lv_scr_act());
  }

  lv_obj_t *battery_, *clock_, *sleep_, *wakes_, *radio_, *memory_, *test_, *light_, *autoSleep_, *autoOff_;
  uint32_t refreshedAt_ = 0;
  hal::BusTest::State shown_ = hal::BusTest::Idle;
};

}  // namespace

const AppInfo settings = {"Settings", "\xEF\x80\x93", []() -> App * { return new Settings; }};

}  // namespace apps
