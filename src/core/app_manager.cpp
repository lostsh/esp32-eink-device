#include "app_manager.h"

#include "apps/apps.h"
#include "hal/hal.h"
#include "ui/ui.h"

namespace app_manager {

static App *active = nullptr;
static const AppInfo *activeInfo = nullptr;
static const AppInfo *next = nullptr;

static void apply() {
  const AppInfo *info = next;
  next = nullptr;
  if (info == activeInfo) return;

  if (active) {
    active->onExit();
    lv_obj_clean(lv_scr_act());
    delete active;
  }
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
  if (hal::homePressed()) goHome();
  if (next) apply();
  ui::updateFrame();
  active->onUpdate();
  lv_timer_handler();
}

void open(const AppInfo &app) {
  if (app.create) next = &app;
}

void goHome() { open(apps::launcher); }

bool busy() { return next || active->busy(); }

}  // namespace app_manager
