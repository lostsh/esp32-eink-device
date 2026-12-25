// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_manager.h"

#include "apps/apps.h"
#include "gps/service.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "off_screen.h"
#include "ui/ui.h"

namespace app_manager {

static App *active = nullptr;
static const AppInfo *activeInfo = nullptr;
static const AppInfo *next = nullptr;
static const char *offNote = nullptr;  // non-null: power-off requested

// Between two points of a long hike, the touch panel would use a third of the battery.
static constexpr uint32_t kTouchSleepMs = 60000;
static bool touchAsleep = false;

// Sleep screen: opened by the side button on the home screen, or alone. Longer when reading a page.
static constexpr uint32_t kSleepMs = 5 * 60000, kReadingSleepMs = 15 * 60000;
static const AppInfo *wakeTo = nullptr;

static bool sleeping() { return activeInfo == &apps::sleeping; }

static void goToSleep() {
  wakeTo = activeInfo;
  open(apps::sleeping);
}

static bool maySleep() {
  static uint32_t checkedAt = 0;
  if (sleeping() || active->busy()) return false;
  if (lv_disp_get_inactive_time(nullptr) < (activeInfo->fullScreen ? kReadingSleepMs : kSleepMs)) return false;
  if (lv_tick_elaps(checkedAt) < 1000) return false;
  checkedAt = lv_tick_get();
  return power::maySleepAlone();
}

static bool mayTouchSleep() {
  static uint32_t checkedAt = 0;
  if (!activeInfo || activeInfo->fullScreen || lv_disp_get_inactive_time(nullptr) < kTouchSleepMs) return false;
  if (lv_tick_elaps(checkedAt) < 1000) return false;
  checkedAt = lv_tick_get();
  const gps::Status s = gps::status();
  return s.power == gps::Power::Resting && s.track.state == gps::Recording::Active;
}

static void setTouchAsleep(bool asleep) {
  if (asleep)
    touchAsleep = hal::sleepTouch();
  else
    hal::wakeTouch(), touchAsleep = false;
  ui::showAsleep(touchAsleep);
}

static void close() {
  if (!active) return;
  active->onExit();
  lv_obj_clean(lv_scr_act());
  delete active;
  active = nullptr;
  activeInfo = nullptr;
}

static void turnOff() {
  close();
  showOffScreen(offNote);
  offNote = nullptr;
  power::off();
  goHome();  // off() only returns in the simulator
}

static void apply() {
  const AppInfo *info = next;
  next = nullptr;
  if (info == activeInfo) return;

  const bool waking = sleeping();
  close();
  if (waking) {
    setTouchAsleep(false);
    hal::pauseBacklight(false);
  }
  hal::requestQualityRefresh();
  activeInfo = info;
  active = info->create();
  active->onInit(info->fullScreen ? ui::buildFullScreen(lv_scr_act())
                                  : ui::buildFrame(lv_scr_act(), info->title, info != &apps::launcher));
  if (sleeping()) {
    setTouchAsleep(true);
    hal::pauseBacklight(true);
  }
}

void begin() {
  ui::styleScreen(lv_scr_act());
  goHome();
}

void update() {
  bool held = hal::homeHeld(), side = hal::sidePressed(), pressed = hal::homePressed() || side;
  if (sleeping()) {  // in a bag, only a long press counts
    if (held) {
      lv_disp_trig_activity(nullptr);
      open(*wakeTo);
    }
    held = side = pressed = false;
  }
  if (held || pressed) lv_disp_trig_activity(nullptr);  // LVGL only sees the touch screen
  if (touchAsleep && (held || pressed)) {
    setTouchAsleep(false);
    side = pressed = false;  // this press only wakes the screen
  }
  if (held)
    open(apps::powerOff);
  else if (side && activeInfo == &apps::launcher)
    goToSleep();
  else if (pressed)
    goHome();
  if (const char *note = power::shouldTurnOff()) shutdown(note);
  if (offNote) turnOff();
  if (next) apply();
  ui::updateFrame();
  active->onUpdate();
  if (!touchAsleep && !next && mayTouchSleep()) setTouchAsleep(true);
  if (!next && !offNote && maySleep()) goToSleep();
  lv_timer_handler();
}

void open(const AppInfo &app) { next = &app; }

void goHome() { open(apps::launcher); }

void shutdown(const char *note) { offNote = note ? note : ""; }

bool busy() { return next || offNote || active->busy(); }

}  // namespace app_manager
