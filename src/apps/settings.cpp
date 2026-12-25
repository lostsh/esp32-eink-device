#include <stdarg.h>
#include <stdio.h>

#include "apps.h"
#include "hal/hal.h"
#include "ui/ui.h"

namespace apps {
namespace {

class Settings : public App {
 public:
  void onInit(lv_obj_t *root) override {
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, 0);
    lv_obj_set_style_pad_row(root, 10, 0);

    const hal::Status &s = hal::status();
    row(root, "Tactile", "%s", s.touch ? s.touch : "absent");
    if (s.sd) row(root, "Carte SD", "%u Mo", static_cast<unsigned>(s.sdSizeMb));
    else row(root, "Carte SD", "absente");
    row(root, "Horloge RTC", "%s", s.rtc ? "OK" : "absente");
    row(root, "Chargeur", "%s", s.charger ? "OK" : "absent");
    battery_ = row(root, "Batterie", "");
    radio_ = row(root, "LoRa 869,618 MHz", "%s", s.radio ? "écoute" : "absent");
    memory_ = row(root, "Mémoire libre", "");
    test_ = row(root, "Test bus SPI", "%s", s.sd && s.radio ? "–" : "SD et LoRa requis");

    lv_obj_t *spacer = ui::box(root);
    lv_obj_set_width(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *light = ui::button(root, "", onLight, this);
    light_ = lv_obj_get_child(light, 0);
    showLight();
    lv_obj_t *buttons[] = {
        light,
        ui::button(root, "Tester SD + LoRa", [](lv_event_t *) { hal::startBusTest(); }),
        ui::button(root, "Nettoyer l'écran", onClean),
    };
    for (lv_obj_t *b : buttons) lv_obj_set_width(b, lv_pct(100));
    refresh();
  }

  void onUpdate() override {
    // Le test met à jour son résultat dès qu'il change ; le reste suit un rythme lent.
    showTest();
    if (lv_tick_elaps(refreshedAt_) >= 30000) refresh();
  }

 private:
  static lv_obj_t *row(lv_obj_t *root, const char *name, const char *fmt, ...) {
    char text[64];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);

    lv_obj_t *line = ui::box(root);
    lv_obj_set_size(line, lv_pct(100), 48);
    lv_obj_align(ui::label(line, &font_ui_24, name), LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *value = ui::label(line, &font_ui_24, text);
    lv_obj_align(value, LV_ALIGN_RIGHT_MID, 0, 0);
    return value;
  }

  void refresh() {
    refreshedAt_ = lv_tick_get();
    char text[64];
    const hal::Battery b = hal::battery();
    if (b.valid) snprintf(text, sizeof text, "%d %%, %d mV, %+d mA", b.percent, b.millivolts, b.milliamps);
    else snprintf(text, sizeof text, "jauge absente");
    ui::setText(battery_, text);

    if (hal::status().radio) {
      const hal::RadioStats r = hal::radioStats();
      if (r.packets) snprintf(text, sizeof text, "%u paquets, %d dBm", static_cast<unsigned>(r.packets), static_cast<int>(r.rssi));
      else snprintf(text, sizeof text, "écoute, 0 paquet");
      ui::setText(radio_, text);
    }
    snprintf(text, sizeof text, "%u Ko + %u Ko PSRAM", static_cast<unsigned>(hal::freeHeap() / 1024),
             static_cast<unsigned>(hal::freePsram() / 1024));
    ui::setText(memory_, text);
  }

  void showTest() {
    const hal::BusTest t = hal::busTest();
    if (t.state == shown_) return;
    shown_ = t.state;
    char text[64];
    switch (t.state) {
      case hal::BusTest::Idle: return;
      case hal::BusTest::Running: snprintf(text, sizeof text, "en cours…"); break;
      case hal::BusTest::Passed:
        snprintf(text, sizeof text, "OK, %u cmd radio, %u ms", static_cast<unsigned>(t.radioOps), static_cast<unsigned>(t.millis));
        break;
      case hal::BusTest::Failed:
        snprintf(text, sizeof text, "ÉCHEC : SD %u, radio %u", static_cast<unsigned>(t.sdErrors), static_cast<unsigned>(t.radioErrors));
        break;
    }
    ui::setText(test_, text);
  }

  void showLight() {
    static const char *const kNames[] = {"éteint", "faible", "moyen", "fort"};
    char text[48];
    snprintf(text, sizeof text, "Éclairage : %s", kNames[hal::backlight()]);
    ui::setText(light_, text);
  }

  static void onLight(lv_event_t *e) {
    hal::setBacklight((hal::backlight() + 1) % 4);
    static_cast<Settings *>(lv_event_get_user_data(e))->showLight();
  }

  static void onClean(lv_event_t *) {
    hal::requestCleanRefresh();
    lv_obj_invalidate(lv_scr_act());
  }

  lv_obj_t *battery_, *radio_, *memory_, *test_, *light_;
  uint32_t refreshedAt_ = 0;
  hal::BusTest::State shown_ = hal::BusTest::Idle;
};

}  // namespace

const AppInfo settings = {"Réglages", "\xEF\x80\x93", []() -> App * { return new Settings; }};

}  // namespace apps
