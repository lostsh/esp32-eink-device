#include <stdarg.h>
#include <stdio.h>

#include "apps.h"
#include "core/app_manager.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "hal/rtc.h"
#include "ui/ui.h"

namespace apps {
namespace {

class Settings : public App {
 public:
  void onInit(lv_obj_t *root) override {
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, 0);

    const hal::Status &s = hal::status();
    battery_ = row(root, "Batterie");
    clock_ = row(root, "Horloge");
    sleep_ = row(root, "Veille");
    wakes_ = row(root, "Réveils");
    radio_ = row(root, "LoRa 869,618 MHz");
    set(radio_, "%s", s.radio ? "écoute" : hal::radioWanted() ? "absent" : "coupée");
    lv_obj_t *sd = row(root, "Carte SD");
    if (s.sd) set(sd, "%u Mo", static_cast<unsigned>(s.sdSizeMb));
    else set(sd, "absente");
    set(row(root, "Tactile, chargeur"), "%s, %s", s.touch ? s.touch : "absent", s.charger ? "OK" : "absent");
    memory_ = row(root, "Mémoire libre");
    test_ = row(root, "Test bus SPI");
    set(test_, "%s", s.sd && s.radio ? "toucher pour lancer" : "SD et LoRa requis");
    lv_obj_t *test = lv_obj_get_parent(test_);
    lv_obj_add_flag(test, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(test, [](lv_event_t *) { hal::startBusTest(); }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *spacer = ui::box(root);
    lv_obj_set_width(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *grid = ui::box(root);
    lv_obj_set_size(grid, lv_pct(100), 4 * 76 + 3 * 12);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 12, 0);
    lv_obj_set_style_pad_column(grid, 12, 0);
    light_ = button(grid, onLight);
    autoSleep_ = button(grid, onAutoSleep);
    autoOff_ = button(grid, onAutoOff);
    set(button(grid, onClean), "Nettoyer l'écran");
    set(button(grid, [](lv_event_t *) { app_manager::open(radioPower); }), "Radio : %s…",
        hal::radioWanted() ? "allumée" : "coupée");
    set(button(grid, [](lv_event_t *) { app_manager::open(offImage); }), "Image d'arrêt…");
    set(button(grid, [](lv_event_t *) { app_manager::open(clockSetup); }), "Régler l'heure…");
    set(button(grid, [](lv_event_t *) { app_manager::open(powerOff); }), "Éteindre…");
    showChoices();
    refresh();
  }

  void onUpdate() override {
    // Le test met à jour son résultat dès qu'il change ; le reste suit un rythme lent, et
    // seulement tant que quelqu'un regarde : l'écran laissé ouvert ne se redessine pas.
    showTest();
    if (lv_tick_elaps(refreshedAt_) >= 30000 && lv_disp_get_inactive_time(nullptr) < 60000) refresh();
  }

 private:
  static lv_obj_t *row(lv_obj_t *root, const char *name) {
    lv_obj_t *line = ui::box(root);
    lv_obj_set_size(line, lv_pct(100), 50);
    lv_obj_align(ui::label(line, &font_ui_24, name), LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *value = ui::label(line, &font_ui_24, "");
    lv_obj_align(value, LV_ALIGN_RIGHT_MID, 0, 0);
    return value;
  }

  // Deux boutons par ligne. Renvoie le label.
  lv_obj_t *button(lv_obj_t *grid, lv_event_cb_t onClick) {
    lv_obj_t *b = ui::button(grid, "", onClick, this);
    lv_obj_set_width(b, 240);
    lv_obj_t *text = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(text, &font_ui_24, 0);
    return text;
  }

  static void set(lv_obj_t *label, const char *fmt, ...) {
    char text[64];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    ui::setText(label, text);
  }

  void refresh() {
    refreshedAt_ = lv_tick_get();
    const hal::Battery b = hal::battery();
    if (b.valid) set(battery_, "%d %%, %d mV, %+d mA", b.percent, b.millivolts, b.milliamps);
    else set(battery_, "jauge absente");

    tm now;
    char text[32] = "pas encore à l'heure";
    if (rtc::now(&now)) strftime(text, sizeof text, "%d/%m/%Y", &now);
    set(clock_, "%s", hal::status().rtc ? text : "absente");

    const power::Stats p = power::stats();
    if (p.blocked) set(sleep_, "%s", p.blocked);
    else set(sleep_, "%u %% du temps", static_cast<unsigned>(p.uptimeS ? uint64_t{p.asleepS} * 100 / p.uptimeS : 0));
    set(wakes_, "écran %u, radio %u", static_cast<unsigned>(p.touch), static_cast<unsigned>(p.radio));

    if (hal::status().radio) {
      const hal::RadioStats r = hal::radioStats();
      if (r.packets) set(radio_, "%u paquets, %d dBm", static_cast<unsigned>(r.packets), static_cast<int>(r.rssi));
      else set(radio_, "écoute, 0 paquet");
    }
    set(memory_, "%u Ko + %u Ko PSRAM", static_cast<unsigned>(hal::freeHeap() / 1024),
        static_cast<unsigned>(hal::freePsram() / 1024));
  }

  void showTest() {
    const hal::BusTest t = hal::busTest();
    if (t.state == shown_) return;
    shown_ = t.state;
    switch (t.state) {
      case hal::BusTest::Idle: return;
      case hal::BusTest::Running: set(test_, "en cours…"); return;
      case hal::BusTest::Passed:
        set(test_, "OK, %u cmd radio, %u ms", static_cast<unsigned>(t.radioOps), static_cast<unsigned>(t.millis));
        return;
      case hal::BusTest::Failed:
        set(test_, "ÉCHEC : SD %u, radio %u", static_cast<unsigned>(t.sdErrors), static_cast<unsigned>(t.radioErrors));
        return;
    }
  }

  void showChoices() {
    static const char *const kLight[] = {"éteint", "faible", "moyen", "fort"};
    set(light_, "Éclairage : %s", kLight[hal::backlight()]);
    set(autoSleep_, "Veille auto : %s", power::autoSleep() ? "oui" : "non");
    lv_obj_set_style_text_align(autoOff_, LV_TEXT_ALIGN_CENTER, 0);
    if (power::autoOffHours())
      set(autoOff_, "Arrêt auto : %d h%s", power::autoOffHours(), power::autoOffPaused() ? "\nen pause (radio)" : "");
    else set(autoOff_, "Arrêt auto : jamais");
  }

  static Settings *self(lv_event_t *e) { return static_cast<Settings *>(lv_event_get_user_data(e)); }

  static void onLight(lv_event_t *e) {
    hal::setBacklight((hal::backlight() + 1) % 4);
    self(e)->showChoices();
  }

  static void onAutoSleep(lv_event_t *e) {
    power::setAutoSleep(!power::autoSleep());
    self(e)->showChoices();
  }

  static void onAutoOff(lv_event_t *e) {
    static constexpr int kHours[] = {0, 2, 8, 24};
    int next = 0;
    for (int i = 0; i < 3; i++)
      if (kHours[i] == power::autoOffHours()) next = kHours[i + 1];
    power::setAutoOffHours(next);
    self(e)->showChoices();
  }

  static void onClean(lv_event_t *) {
    hal::requestCleanRefresh();
    lv_obj_invalidate(lv_scr_act());
  }

  lv_obj_t *battery_, *clock_, *sleep_, *wakes_, *radio_, *memory_, *test_, *light_, *autoSleep_, *autoOff_;
  uint32_t refreshedAt_ = 0;
  hal::BusTest::State shown_ = hal::BusTest::Idle;
};

}  // namespace

const AppInfo settings = {"Réglages", "\xEF\x80\x93", []() -> App * { return new Settings; }};

}  // namespace apps
