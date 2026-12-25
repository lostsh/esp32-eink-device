#include "apps.h"
#include "core/app_manager.h"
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

    ui::label(root, &font_ui_32, "Éteindre l'appareil ?");
    lv_obj_t *help = ui::label(root, &font_ui_24,
                               power::usbPresent()
                                   ? "USB branché : la batterie continue de charger. L'arrêt complet se fait dans "
                                     "les dix minutes après le débranchement.\n\nPour rallumer : bouton BOOT, "
                                     "ou PWR maintenu deux secondes une fois débranché."
                                   : "Pour rallumer : maintenir le bouton PWR deux secondes, ou brancher l'USB.");
    lv_label_set_long_mode(help, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(help, lv_pct(100));

    lv_obj_t *buttons[] = {
        ui::button(root, "Éteindre", [](lv_event_t *) { app_manager::shutdown(); }),
        ui::button(root, "Annuler", [](lv_event_t *) { app_manager::goHome(); }),
    };
    for (lv_obj_t *b : buttons) lv_obj_set_width(b, lv_pct(100));
  }
};

}  // namespace

const AppInfo powerOff = {"Extinction", nullptr, []() -> App * { return new PowerOff; }};

}  // namespace apps
