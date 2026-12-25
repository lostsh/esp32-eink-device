#include <math.h>
#include <stdio.h>

#include "apps.h"
#include "feeds/parse.h"
#include "feeds/service.h"
#include "feeds/text.h"
#include "ui/ui.h"

namespace apps {
namespace {

struct Condition {
  const char *text;
  const char *icon;  // glyphe de font_icons_96
};

// Codes météo OMM renvoyés par Open-Meteo.
Condition describe(int code) {
  static constexpr char kSun[] = "\xEF\x86\x85", kSunCloud[] = "\xEF\x9B\x84", kCloud[] = "\xEF\x83\x82",
                        kFog[] = "\xEF\x9D\x9F", kRain[] = "\xEF\x9C\xBD", kShowers[] = "\xEF\x9D\x80",
                        kSnow[] = "\xEF\x8B\x9C", kStorm[] = "\xEF\x83\xA7";
  if (code == 0) return {"Ciel dégagé", kSun};
  if (code == 1) return {"Plutôt dégagé", kSun};
  if (code == 2) return {"Partiellement nuageux", kSunCloud};
  if (code == 45 || code == 48) return {"Brouillard", kFog};
  if (code >= 51 && code <= 57) return {"Bruine", kRain};
  if (code == 65 || code == 67) return {"Forte pluie", kShowers};
  if (code >= 61 && code <= 67) return {"Pluie", kRain};
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return {"Neige", kSnow};
  if (code >= 80 && code <= 82) return {"Averses", kShowers};
  if (code >= 95) return {"Orages", kStorm};
  return {"Couvert", kCloud};
}

class Dashboard : public App {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    body_ = ui::box(root);
    lv_obj_set_width(body_, lv_pct(100));
    lv_obj_set_flex_grow(body_, 1);
    lv_obj_set_flex_flow(body_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(body_, 24, 0);
    lv_obj_set_style_pad_top(body_, 14, 0);
    addFooter();
    addTabs();
    reload();
  }

  void onUpdate() override {
    if (feeds::syncDue()) feeds::sync();
    if (feeds::revision() != revision_) reload();
  }

 private:
  enum Tab { Today, Cyber, Tech, TabCount };

  // --- Cadre ---

  void addFooter() {
    lv_obj_t *footer = ui::box(root_);
    lv_obj_set_size(footer, lv_pct(100), 76);
    status_ = ui::label(footer, &font_ui_22, "");
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_size(status_, 420, 28);
    lv_obj_align(status_, LV_ALIGN_LEFT_MID, 24, 0);
    lv_obj_t *refresh = ui::box(footer);
    lv_obj_set_size(refresh, 100, 76);
    lv_obj_align(refresh, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_flag(refresh, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(refresh, [](lv_event_t *) { feeds::sync(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_center(ui::label(refresh, &font_ui_32, LV_SYMBOL_REFRESH));
  }

  void addTabs() {
    static const char *const kNames[] = {"Aujourd'hui", "Cyber", "Tech"};
    lv_obj_t *bar = ui::box(root_);
    lv_obj_set_size(bar, lv_pct(100), 84);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    for (int i = 0; i < TabCount; i++) {
      tabs_[i] = ui::box(bar);
      lv_obj_set_height(tabs_[i], lv_pct(100));
      lv_obj_set_flex_grow(tabs_[i], 1);
      lv_obj_set_style_bg_color(tabs_[i], lv_color_black(), 0);
      lv_obj_set_style_border_width(tabs_[i], 3, 0);
      lv_obj_set_style_border_side(tabs_[i], LV_BORDER_SIDE_TOP, 0);
      lv_obj_set_style_border_color(tabs_[i], lv_color_black(), 0);
      lv_obj_add_flag(tabs_[i], LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(tabs_[i], onTab, LV_EVENT_CLICKED, this);
      lv_obj_center(ui::label(tabs_[i], &font_ui_24, kNames[i]));
    }
  }

  static void onTab(lv_event_t *e) {
    auto *self = static_cast<Dashboard *>(lv_event_get_user_data(e));
    for (int i = 0; i < TabCount; i++) {
      if (self->tabs_[i] == lv_event_get_current_target(e) && self->tab_ != i) {
        self->tab_ = static_cast<Tab>(i);
        self->showBody();
      }
    }
  }

  void reload() {
    revision_ = feeds::revision();
    const feeds::Snapshot s = feeds::snapshot();
    const bool running = s.state == feeds::SyncState::Running;
    std::string text = running ? "Mise à jour en cours…" : s.message;
    if (text.empty() && !s.data.syncedAt.empty()) text = "Mis à jour le " + s.data.syncedAt;
    ui::setText(status_, text.c_str());
    // Pendant la synchro les données ne changent pas : ne pas reconstruire la page pour rien.
    if (running && built_) return;
    if (qr_) closeQr();
    data_ = s.data;
    showBody();
  }

  void showBody() {
    built_ = true;
    for (int i = 0; i < TabCount; i++) {
      const bool on = i == tab_;
      lv_obj_set_style_bg_opa(tabs_[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
      lv_obj_set_style_text_color(lv_obj_get_child(tabs_[i], 0), on ? lv_color_white() : lv_color_black(), 0);
    }
    lv_obj_clean(body_);
    if (data_.weather.code < 0 && data_.alerts.items.empty() && data_.lobsters.items.empty()) return showHelp();
    switch (tab_) {
      case Today:
        showWeather();
        section("Dernière alerte", data_.alerts, 1);
        section("À lire", data_.lobsters, 1);
        break;
      case Cyber:
        section("Alertes CERT-FR", data_.alerts, 3);
        section("Failles exploitées", data_.exploited, 4);
        break;
      default:
        section("Lobsters", data_.lobsters, 4);
        section("LinuxFr.org", data_.linuxfr, 2);
    }
    // Plutôt une ligne en moins qu'une ligne coupée.
    lv_obj_update_layout(body_);
    while (lv_obj_get_child_cnt(body_) > 0) {
      lv_obj_t *last = lv_obj_get_child(body_, -1);
      if (lv_obj_get_y(last) + lv_obj_get_height(last) <= lv_obj_get_content_height(body_)) break;
      lv_obj_del(last);
    }
  }

  void showHelp() {
    lv_obj_t *l = ui::label(body_, &font_ui_24,
                            "Pas encore de données.\n\n"
                            "1. Copie config.example.json sur la carte SD sous le nom config.json.\n\n"
                            "2. Remplis ton réseau Wi-Fi et ta ville.\n\n"
                            "3. Insère la carte SD, redémarre, puis touche l'icône en bas à droite.");
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_pad_top(l, 40, 0);
  }

  // --- Météo ---

  void showWeather() {
    const feeds::Weather &w = data_.weather;
    if (w.code < 0) return;
    char text[96];
    const Condition sky = describe(w.code);

    lv_obj_t *head = ui::label(body_, &font_ui_24, (w.city + ", " + feeds::longDate(w.date) + (w.stale ? " (ancien)" : "")).c_str());
    lv_label_set_long_mode(head, LV_LABEL_LONG_DOT);
    lv_obj_set_size(head, lv_pct(100), 30);

    lv_obj_t *main = ui::box(body_);
    lv_obj_set_size(main, lv_pct(100), 150);
    lv_obj_t *icon = ui::label(main, &font_icons_96, sky.icon);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, 6, 0);
    snprintf(text, sizeof text, "%d°", rounded(w.high));
    lv_obj_t *high = ui::label(main, &font_digits_72, text);
    lv_obj_align(high, LV_ALIGN_TOP_LEFT, 170, 14);
    snprintf(text, sizeof text, "min %d°", rounded(w.low));
    lv_obj_align_to(ui::label(main, &font_ui_32, text), high, LV_ALIGN_OUT_RIGHT_BOTTOM, 16, -8);
    lv_obj_align(ui::label(main, &font_ui_32, sky.text), LV_ALIGN_BOTTOM_LEFT, 172, -8);

    ui::label(body_, &font_ui_24, feeds::rainSummary(w).c_str());
    snprintf(text, sizeof text, "Vent %d km/h · Soleil %s – %s", rounded(w.wind), w.sunrise.c_str(), w.sunset.c_str());
    lv_obj_set_style_pad_top(ui::label(body_, &font_ui_22, text), 8, 0);

    lv_obj_t *strip = ui::box(body_);
    lv_obj_set_size(strip, lv_pct(100), 130);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int h = 8; h < 24; h += 3) {
      lv_obj_t *slot = ui::box(strip);
      lv_obj_set_size(slot, 80, 100);
      snprintf(text, sizeof text, "%d h", h);
      lv_obj_align(ui::label(slot, &font_ui_22, text), LV_ALIGN_TOP_MID, 0, 0);
      snprintf(text, sizeof text, "%d°", rounded(w.hours[h].temperature));
      lv_obj_align(ui::label(slot, &font_ui_32, text), LV_ALIGN_CENTER, 4, 0);
      snprintf(text, sizeof text, "%d %%", w.hours[h].rainChance);
      lv_obj_align(ui::label(slot, &font_ui_22, text), LV_ALIGN_BOTTOM_MID, 0, 0);
    }
  }

  static int rounded(float v) { return static_cast<int>(lroundf(v)); }

  // --- Listes ---

  void section(const char *title, const feeds::Section &s, size_t limit) {
    lv_obj_t *head = ui::label(body_, &font_ui_24, (std::string(title) + (s.stale ? " (ancien)" : "")).c_str());
    lv_obj_set_width(head, lv_pct(100));
    lv_obj_set_style_pad_top(head, 10, 0);
    lv_obj_set_style_pad_bottom(head, 4, 0);
    lv_obj_set_style_border_width(head, 3, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_left(head, -3, 0);  // LVGL réserve la bordure des quatre côtés
    if (s.items.empty()) ui::label(body_, &font_ui_22, "Indisponible");
    for (size_t i = 0; i < s.items.size() && i < limit; i++) row(s.items[i]);
  }

  void row(const feeds::Item &item) {
    lv_obj_t *line = ui::box(body_);
    lv_obj_set_width(line, lv_pct(100));
    lv_obj_set_height(line, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(line, 8, 0);
    lv_obj_set_style_border_width(line, 1, 0);
    lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(line, lv_color_hex(0x888888), 0);

    lv_obj_t *title = ui::label(line, &font_ui_24, item.title.c_str());
    lv_obj_set_width(title, lv_pct(100));
    // Deux lignes au plus, une seule si le titre est court.
    lv_point_t size;
    lv_txt_get_size(&size, item.title.c_str(), &font_ui_24, 0, 0, 492, LV_TEXT_FLAG_NONE);
    const int lineHeight = lv_font_get_line_height(&font_ui_24);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_height(title, size.y > lineHeight ? 2 * lineHeight : lineHeight);
    ui::label(line, &font_ui_22, item.meta.c_str());

    if (item.url.empty()) return;
    lv_obj_add_flag(line, LV_OBJ_FLAG_CLICKABLE);
    // L'élément appartient à data_, qui ne change qu'avec une reconstruction de la page.
    lv_obj_set_user_data(line, const_cast<feeds::Item *>(&item));
    lv_obj_add_event_cb(line, onItem, LV_EVENT_CLICKED, this);
  }

  // --- QR code : ouvre l'article sur le téléphone ---

  static void onItem(lv_event_t *e) {
    static_cast<Dashboard *>(lv_event_get_user_data(e))
        ->openQr(*static_cast<feeds::Item *>(lv_obj_get_user_data(lv_event_get_current_target(e))));
  }

  void openQr(const feeds::Item &item) {
    qr_ = ui::box(root_);
    lv_obj_add_flag(qr_, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(qr_, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(qr_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qr_, LV_OPA_COVER, 0);
    lv_obj_add_flag(qr_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(qr_, [](lv_event_t *e) { static_cast<Dashboard *>(lv_event_get_user_data(e))->closeQr(); },
                        LV_EVENT_CLICKED, this);

    lv_obj_t *title = ui::label(qr_, &font_ui_32, item.title.c_str());
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_size(title, 480, 4 * lv_font_get_line_height(&font_ui_32));
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_t *code = lv_qrcode_create(qr_, 400, lv_color_black(), lv_color_white());
    lv_obj_align(code, LV_ALIGN_CENTER, 0, 50);
    if (lv_qrcode_update(code, item.url.data(), item.url.size()) != LV_RES_OK) lv_obj_del(code);
    lv_obj_align(ui::label(qr_, &font_ui_24, "Scanne pour lire. Touche pour fermer."), LV_ALIGN_BOTTOM_MID, 0, -50);
  }

  void closeQr() {
    lv_obj_del_async(qr_);
    qr_ = nullptr;
  }

  lv_obj_t *root_, *body_, *status_, *tabs_[TabCount], *qr_ = nullptr;
  Tab tab_ = Today;
  bool built_ = false;
  uint32_t revision_ = 0;
  feeds::Dashboard data_;
};

}  // namespace

const AppInfo dashboard = {"Dashboard", "\xEF\x87\xAA", []() -> App * { return new Dashboard; }};

}  // namespace apps
