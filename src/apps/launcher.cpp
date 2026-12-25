#include "apps.h"
#include "core/app_manager.h"
#include "ui/ui.h"

namespace apps {

// Glyphes FontAwesome : book-open, broadcast-tower.
const AppInfo reader = {"Liseuse", "\xEF\x94\x98", nullptr};
const AppInfo mesh = {"MeshCore", "\xEF\x94\x99", nullptr};

namespace {

class Launcher : public App {
 public:
  void onInit(lv_obj_t *root) override {
    static const AppInfo *const kTiles[] = {&reader, &mesh, &dashboard, &settings};
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
    for (const AppInfo *app : kTiles) addTile(root, app);
  }

 private:
  static void addTile(lv_obj_t *root, const AppInfo *app) {
    const bool ready = app->create != nullptr;
    const lv_color_t ink = ready ? lv_color_black() : lv_color_hex(0x666666);

    lv_obj_t *tile = ui::box(root);
    lv_obj_set_size(tile, 236, 340);
    lv_obj_set_style_border_width(tile, ready ? 4 : 2, 0);
    lv_obj_set_style_border_color(tile, ink, 0);
    lv_obj_set_style_radius(tile, 20, 0);

    lv_obj_t *icon = ui::label(tile, &font_icons_96, app->icon);
    lv_obj_set_style_text_color(icon, ink, 0);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -40);
    lv_obj_t *name = ui::label(tile, &font_ui_32, app->title);
    lv_obj_set_style_text_color(name, ink, 0);
    lv_obj_align(name, LV_ALIGN_CENTER, 0, 70);

    if (ready) {
      lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(
          tile, [](lv_event_t *e) { app_manager::open(*static_cast<const AppInfo *>(lv_event_get_user_data(e))); },
          LV_EVENT_CLICKED, const_cast<AppInfo *>(app));
    } else {
      lv_obj_t *soon = ui::label(tile, &font_ui_24, "à venir");
      lv_obj_set_style_text_color(soon, ink, 0);
      lv_obj_align(soon, LV_ALIGN_CENTER, 0, 115);
    }
  }
};

}  // namespace

const AppInfo launcher = {"Accueil", nullptr, []() -> App * { return new Launcher; }};

}  // namespace apps
