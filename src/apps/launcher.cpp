#include <stdio.h>

#include "apps.h"
#include "core/app_manager.h"
#include "mesh/service.h"
#include "ui/ui.h"

namespace apps {
namespace {

class Launcher : public App {
 public:
  void onInit(lv_obj_t *root) override {
    static const AppInfo *const kTiles[] = {&reader, &mesh, &dashboard, &settings};
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
    for (const AppInfo *app : kTiles) addTile(root, app);
  }

  // Un message reçu se voit depuis l'accueil.
  void onUpdate() override {
    const int unread = messaging::unread();
    if (unread == shown_) return;
    shown_ = unread;
    char text[24] = "";
    if (unread) snprintf(text, sizeof text, unread > 1 ? "%d non lus" : "%d non lu", unread);
    ui::setText(unread_, text);
  }

 private:
  void addTile(lv_obj_t *root, const AppInfo *app) {
    lv_obj_t *tile = ui::box(root);
    lv_obj_set_size(tile, 236, 340);
    lv_obj_set_style_border_width(tile, 4, 0);
    lv_obj_set_style_border_color(tile, lv_color_black(), 0);
    lv_obj_set_style_radius(tile, 20, 0);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        tile, [](lv_event_t *e) { app_manager::open(*static_cast<const AppInfo *>(lv_event_get_user_data(e))); },
        LV_EVENT_CLICKED, const_cast<AppInfo *>(app));

    lv_obj_align(ui::label(tile, &font_icons_96, app->icon), LV_ALIGN_CENTER, 0, -40);
    lv_obj_align(ui::label(tile, &font_ui_32, app->title), LV_ALIGN_CENTER, 0, 70);
    if (app == &mesh) lv_obj_align(unread_ = ui::label(tile, &font_ui_24, ""), LV_ALIGN_CENTER, 0, 115);
  }

  lv_obj_t *unread_ = nullptr;
  int shown_ = 0;
};

}  // namespace

const AppInfo launcher = {"Accueil", nullptr, []() -> App * { return new Launcher; }};

}  // namespace apps
