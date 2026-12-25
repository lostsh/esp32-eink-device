#include "apps.h"
#include "core/app_manager.h"
#include "hal/hal.h"
#include "ui/ui.h"

namespace apps {
namespace {

class RadioPower : public App {
 public:
  void onInit(lv_obj_t *root) override {
    const bool on = hal::radioWanted();
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(root, 36, 0);
    lv_obj_set_style_pad_row(root, 36, 0);

    ui::label(root, &font_ui_32, on ? "Couper la radio et le GPS ?" : "Allumer la radio ?");
    lv_obj_t *help = ui::label(root, &font_ui_24,
                               on ? "La batterie tiendra bien plus longtemps, mais MeshCore ne recevra et n'enverra "
                                    "plus rien.\n\nLe GPS, inutilisé, consomme en permanence. Il partage "
                                    "l'alimentation de la radio : on ne peut couper que les deux."
                                  : "MeshCore recevra de nouveau les messages. Le GPS se rallume aussi : la batterie "
                                    "tiendra moins longtemps.");
    lv_label_set_long_mode(help, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(help, lv_pct(100));

    lv_obj_t *confirm = ui::button(root, on ? "Couper et redémarrer" : "Allumer et redémarrer", onConfirm, this);
    text_ = lv_obj_get_child(confirm, 0);
    lv_obj_t *cancel = ui::button(root, "Annuler", [](lv_event_t *) { app_manager::open(settings); });
    lv_obj_set_width(confirm, lv_pct(100));
    lv_obj_set_width(cancel, lv_pct(100));
  }

  void onUpdate() override {
    // Le temps d'afficher « Redémarrage… ».
    if (!confirmed_ || lv_tick_elaps(confirmedAt_) < 1000) return;
    confirmed_ = false;
    hal::setRadio(!hal::radioWanted());
  }

  bool busy() const override { return confirmed_; }

 private:
  static void onConfirm(lv_event_t *e) {
    auto *self = static_cast<RadioPower *>(lv_event_get_user_data(e));
    if (self->confirmed_) return;
    self->confirmed_ = true;
    self->confirmedAt_ = lv_tick_get();
    ui::setText(self->text_, "Redémarrage…");
  }

  lv_obj_t *text_ = nullptr;
  bool confirmed_ = false;
  uint32_t confirmedAt_ = 0;
};

}  // namespace

const AppInfo radioPower = {"Radio", nullptr, []() -> App * { return new RadioPower; }};

}  // namespace apps
