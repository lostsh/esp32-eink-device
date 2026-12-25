#include "app_manager.h"

#include "apps/apps.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "off_screen.h"
#include "ui/ui.h"

namespace app_manager {

static App *active = nullptr;
static const AppInfo *activeInfo = nullptr;
static const AppInfo *next = nullptr;
static const char *offNote = nullptr;  // non nul : extinction demandée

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
  goHome();  // off() ne revient que dans le simulateur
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
  const bool held = hal::homeHeld(), pressed = hal::homePressed();
  if (held || pressed) lv_disp_trig_activity(nullptr);  // LVGL ne voit que l'écran tactile
  if (held) open(apps::powerOff);
  else if (pressed) goHome();
  if (const char *note = power::shouldTurnOff()) shutdown(note);
  if (offNote) turnOff();
  if (next) apply();
  ui::updateFrame();
  active->onUpdate();
  lv_timer_handler();
}

void open(const AppInfo &app) {
  if (app.create) next = &app;
}

void goHome() { open(apps::launcher); }

void shutdown(const char *note) { offNote = note ? note : ""; }

bool busy() { return next || offNote || active->busy(); }

}  // namespace app_manager
