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

static bool mayTouchSleep() {
  static uint32_t checkedAt = 0;
  if (!activeInfo || activeInfo->fullScreen || lv_disp_get_inactive_time(nullptr) < kTouchSleepMs) return false;
  if (lv_tick_elaps(checkedAt) < 1000) return false;
  checkedAt = lv_tick_get();
  const gps::Status s = gps::status();
  return s.power == gps::Power::Resting && s.track.state == gps::Recording::Active;
}

static void setTouchAsleep(bool asleep) {
  if (asleep) touchAsleep = hal::sleepTouch();
  else hal::wakeTouch(), touchAsleep = false;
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

  close();
  hal::requestQualityRefresh();
  activeInfo = info;
  active = info->create();
  active->onInit(info->fullScreen ? ui::buildFullScreen(lv_scr_act())
                                  : ui::buildFrame(lv_scr_act(), info->title, info != &apps::launcher));
}

void begin() {
  ui::styleScreen(lv_scr_act());
  goHome();
}

void update() {
  const bool held = hal::homeHeld();
  bool pressed = hal::homePressed();
  if (held || pressed) lv_disp_trig_activity(nullptr);  // LVGL only sees the touch screen
  if (touchAsleep && (held || pressed)) {
    setTouchAsleep(false);
    pressed = false;  // this press only wakes the screen
  }
  if (held) open(apps::powerOff);
  else if (pressed) goHome();
  if (const char *note = power::shouldTurnOff()) shutdown(note);
  if (offNote) turnOff();
  if (next) apply();
  ui::updateFrame();
  active->onUpdate();
  if (!touchAsleep && !next && mayTouchSleep()) setTouchAsleep(true);
  lv_timer_handler();
}

void open(const AppInfo &app) {
  next = &app;
}

void goHome() { open(apps::launcher); }

void shutdown(const char *note) { offNote = note ? note : ""; }

bool busy() { return next || offNote || active->busy(); }

}  // namespace app_manager
