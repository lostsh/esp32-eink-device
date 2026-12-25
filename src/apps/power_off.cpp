// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <string>

#include "apps.h"
#include "core/app_manager.h"
#include "gps/service.h"
#include "hal/power.h"
#include "ui/ui.h"

namespace apps {
namespace {

class PowerOff : public App {
 public:
  void onInit(lv_obj_t *root) override {
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(root, 36, 0);
    lv_obj_set_style_pad_row(root, 36, 0);

    ui::label(root, &font_ui_32, "Turn off the device?");
    std::string text;
    const gps::Track track = gps::status().track;
    if (track.state != gps::Recording::Idle)
      text = track.error ? "The SD card cannot be written: the end of the track being recorded will be lost.\n\n"
                         : "A track is being recorded: it will be saved and stopped.\n\n";
    text += power::usbPresent() ? "USB is plugged in: the battery keeps charging. The device shuts down fully within "
                                  "ten minutes of being unplugged.\n\nTo turn it back on: BOOT button, "
                                  "or hold PWR for two seconds once unplugged."
                                : "To turn it back on: hold the PWR button for two seconds, or plug in USB.";
    lv_obj_t *help = ui::label(root, &font_ui_24, text.c_str());
    lv_label_set_long_mode(help, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(help, lv_pct(100));

    lv_obj_t *buttons[] = {
        ui::button(root, "Turn off", [](lv_event_t *) { app_manager::shutdown(); }),
        ui::button(root, "Cancel", [](lv_event_t *) { app_manager::goHome(); }),
    };
    for (lv_obj_t *b : buttons) lv_obj_set_width(b, lv_pct(100));
  }
};

}  // namespace

const AppInfo powerOff = {"Power off", nullptr, []() -> App * { return new PowerOff; }};

}  // namespace apps
