// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>

#include "apps.h"
#include "core/app_manager.h"
#include "gps/service.h"
#include "hike/service.h"
#include "mesh/service.h"
#include "ui/ui.h"

namespace apps {
namespace {

constexpr int kGap = 22, kWidth = (540 - 3 * kGap) / 2, kBarHeight = 120;
constexpr uint32_t kCheckMs = 1000;
// The distance walked changes all the time: it only follows slowly, and slower still when nobody looks.
constexpr uint32_t kDistanceMs = 60000, kIdleDistanceMs = 10 * 60000;

class Launcher : public App {
 public:
  // Four apps, and the settings below in a flat bar.
  void onInit(lv_obj_t *root) override {
    lv_obj_update_layout(root);
    const int height = (lv_obj_get_height(root) - kBarHeight - 4 * kGap) / 2;
    static const AppInfo *const kTiles[] = {&reader, &mesh, &dashboard, &gps};
    for (int i = 0; i < 4; i++) {
      const AppInfo *app = kTiles[i];
      lv_obj_t *tile =
          addTile(root, app, kGap + i % 2 * (kWidth + kGap), kGap + i / 2 * (height + kGap), kWidth, height);
      lv_obj_align(ui::label(tile, &font_icons_96, app->icon), LV_ALIGN_CENTER, 0, -40);
      lv_obj_align(ui::label(tile, &font_ui_32, app->title), LV_ALIGN_CENTER, 0, 66);
      if (app == &mesh) unread_ = addLine(tile);
      if (app == &gps) track_ = addLine(tile);
    }
    lv_obj_t *bar = addTile(root, &settings, kGap, 3 * kGap + 2 * height, 2 * kWidth + kGap, kBarHeight);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 20, 0);
    ui::label(bar, &font_digits_48, settings.icon);
    ui::label(bar, &font_ui_32, settings.title);
    showTrack();
  }

  // A received message and the recording show on the home screen.
  void onUpdate() override {
    const int unread = messaging::unread();
    if (unread != shown_) {
      shown_ = unread;
      char text[24] = "";
      if (unread) snprintf(text, sizeof text, "%d unread", unread);
      ui::setText(unread_, text);
    }
    if (lv_tick_elaps(checkedAt_) >= kCheckMs) showTrack();
  }

 private:
  static lv_obj_t *addTile(lv_obj_t *root, const AppInfo *app, int x, int y, int width, int height) {
    lv_obj_t *tile = ui::box(root);
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_size(tile, width, height);
    lv_obj_set_style_border_width(tile, 4, 0);
    lv_obj_set_style_border_color(tile, lv_color_black(), 0);
    lv_obj_set_style_radius(tile, 20, 0);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        tile, [](lv_event_t *e) { app_manager::open(*static_cast<const AppInfo *>(lv_event_get_user_data(e))); },
        LV_EVENT_CLICKED, const_cast<AppInfo *>(app));
    return tile;
  }

  static lv_obj_t *addLine(lv_obj_t *tile) {
    lv_obj_t *line = ui::label(tile, &font_ui_22, "");
    lv_obj_align(line, LV_ALIGN_CENTER, 0, 110);
    return line;
  }

  void showTrack() {
    checkedAt_ = lv_tick_get();
    const gps::Status s = gps::status();
    const bool trouble = s.track.error || s.power == gps::Power::Missing;
    const hike::Guide g = hike::guide();
    const bool lost = g.joined && g.off && s.power != gps::Power::Off;
    const char *state = trouble && s.track.state == gps::Recording::Active ? "Not saving"
                        : lost                                             ? "Off route"
                        : s.track.notResumed()                             ? "Not recording"
                        : s.track.state == gps::Recording::Active          ? "Recording"
                        : s.track.state == gps::Recording::Paused          ? "Paused"
                        : s.power != gps::Power::Off                       ? "On"
                                                                           : "";
    const uint32_t pace = lv_disp_get_inactive_time(nullptr) < 5 * 60000 ? kDistanceMs : kIdleDistanceMs;
    if (state == state_ && lv_tick_elaps(trackAt_) < pace) return;
    state_ = state;
    trackAt_ = lv_tick_get();
    char text[32];
    if (s.track.state == gps::Recording::Idle || trouble || lost)
      snprintf(text, sizeof text, "%s", state);
    else
      snprintf(text, sizeof text, s.track.distanceM < 99950 ? "%s %.1f km" : "%s %.0f km", state,
               s.track.distanceM / 1000.f);
    ui::setText(track_, text);
  }

  lv_obj_t *unread_ = nullptr, *track_ = nullptr;
  int shown_ = 0;
  const char *state_ = "";
  uint32_t checkedAt_ = 0, trackAt_ = 0;
};

}  // namespace

const AppInfo launcher = {"Home", nullptr, []() -> App * { return new Launcher; }};

}  // namespace apps
