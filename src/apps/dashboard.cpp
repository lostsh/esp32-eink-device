// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <math.h>
#include <stdio.h>

#include "apps.h"
#include "article.h"
#include "feeds/parse.h"
#include "feeds/service.h"
#include "feeds/text.h"
#include "ui/scroll.h"
#include "ui/ui.h"

namespace apps {
namespace {

struct Condition {
  const char *text;
  const char *icon;  // glyph from font_icons_96
};

// WMO weather codes returned by Open-Meteo.
Condition describe(int code) {
  static constexpr char kSun[] = "\xEF\x86\x85", kSunCloud[] = "\xEF\x9B\x84", kCloud[] = "\xEF\x83\x82",
                        kFog[] = "\xEF\x9D\x9F", kRain[] = "\xEF\x9C\xBD", kShowers[] = "\xEF\x9D\x80",
                        kSnow[] = "\xEF\x8B\x9C", kStorm[] = "\xEF\x83\xA7";
  if (code == 0) return {"Clear sky", kSun};
  if (code == 1) return {"Mostly clear", kSun};
  if (code == 2) return {"Partly cloudy", kSunCloud};
  if (code == 45 || code == 48) return {"Fog", kFog};
  if (code >= 51 && code <= 57) return {"Drizzle", kRain};
  if (code == 65 || code == 67) return {"Heavy rain", kShowers};
  if (code >= 61 && code <= 67) return {"Rain", kRain};
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return {"Snow", kSnow};
  if (code >= 80 && code <= 82) return {"Showers", kShowers};
  if (code >= 95) return {"Thunderstorms", kStorm};
  return {"Overcast", kCloud};
}

class Dashboard : public App {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    body_ = ui::box(root);
    lv_obj_set_width(body_, lv_pct(100));
    lv_obj_set_flex_grow(body_, 1);
    addFooter();
    addTabs();
    reload();
  }

  void onUpdate() override {
    if (feeds::syncDue()) feeds::sync();
    // Behind an article, the list waits: nothing must change on the screen while reading.
    if (!article_ && feeds::revision() != revision_) reload();
  }

 private:
  enum Tab { Today, Cyber, Tech, TabCount };
  static constexpr int kMargin = 24, kInner = 540 - 2 * kMargin;
  static constexpr int kScrollX = 540 - ui::kScrollWidth - 8;

  // --- Frame ---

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
    static const char *const kNames[] = {"Today", "Cyber", "Tech"};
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
        self->before_.clear();
        self->first_ = 0;
        self->showBody();
      }
    }
  }

  void reload() {
    revision_ = feeds::revision();
    const feeds::Snapshot s = feeds::snapshot();
    const bool running = s.state == feeds::SyncState::Running;
    std::string text = running ? "Updating…" : s.message;
    if (text.empty() && !s.data.syncedAt.empty()) text = "Updated " + s.data.syncedAt;
    ui::setText(status_, text.c_str());
    // The data does not change during a sync: do not rebuild the page for nothing.
    if (running && built_) return;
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
    // May be called from the event of an arrow: the old page is destroyed afterwards.
    if (page_) {
      lv_obj_add_flag(page_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_del_async(page_);
    }
    page_ = ui::box(body_);
    lv_obj_set_size(page_, lv_pct(100), lv_pct(100));
    addColumn(kInner);
    if (data_.weather.code < 0 && data_.alerts.items.empty() && data_.lobsters.items.empty()) return showHelp();
    switch (tab_) {
      case Today:
        showWeather();
        section("Latest alert", data_.alerts, 0);
        section("Worth reading", data_.lobsters, 0);
        // Better one line less than a truncated line.
        while (overflows()) lv_obj_del(lv_obj_get_child(column_, -1));
        break;
      case Cyber:
        showLists({{"CERT-FR alerts", data_.alerts}, {"Exploited vulnerabilities", data_.exploited}});
        break;
      default:
        showLists({{"Lobsters", data_.lobsters}, {"LinuxFr.org", data_.linuxfr}});
    }
  }

  void addColumn(int width) {
    column_ = ui::box(page_);
    lv_obj_set_pos(column_, kMargin, 14);
    lv_obj_update_layout(page_);
    lv_obj_set_size(column_, width, lv_obj_get_height(page_) - 14);
    lv_obj_set_flex_flow(column_, LV_FLEX_FLOW_COLUMN);
    width_ = width;
  }

  bool overflows() const {
    lv_obj_update_layout(column_);
    const lv_obj_t *last = lv_obj_get_child(column_, -1);
    return last && lv_obj_get_y(last) + lv_obj_get_height(last) > lv_obj_get_height(column_);
  }

  void showHelp() {
    lv_obj_t *l = ui::label(column_, &font_ui_24,
                            "No data yet.\n\n"
                            "1. Copy config.example.json to the SD card as config.json.\n\n"
                            "2. Fill in your Wi-Fi network and your city.\n\n"
                            "3. Insert the SD card, restart, then tap the icon at the bottom right.");
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_pad_top(l, 40, 0);
  }

  // --- Weather ---

  void showWeather() {
    const feeds::Weather &w = data_.weather;
    if (w.code < 0) return;
    char text[96];
    const Condition sky = describe(w.code);

    lv_obj_t *head =
        ui::label(column_, &font_ui_24, (w.city + ", " + feeds::longDate(w.date) + (w.stale ? " (old)" : "")).c_str());
    lv_label_set_long_mode(head, LV_LABEL_LONG_DOT);
    lv_obj_set_size(head, lv_pct(100), 30);

    lv_obj_t *main = ui::box(column_);
    lv_obj_set_size(main, lv_pct(100), 150);
    lv_obj_t *icon = ui::label(main, &font_icons_96, sky.icon);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, 6, 0);
    snprintf(text, sizeof text, "%d°", rounded(w.high));
    lv_obj_t *high = ui::label(main, &font_digits_72, text);
    lv_obj_align(high, LV_ALIGN_TOP_LEFT, 170, 14);
    snprintf(text, sizeof text, "min %d°", rounded(w.low));
    lv_obj_align_to(ui::label(main, &font_ui_32, text), high, LV_ALIGN_OUT_RIGHT_BOTTOM, 16, -8);
    lv_obj_align(ui::label(main, &font_ui_32, sky.text), LV_ALIGN_BOTTOM_LEFT, 172, -8);

    ui::label(column_, &font_ui_24, feeds::rainSummary(w).c_str());
    snprintf(text, sizeof text, "Wind %d km/h · Sun %s – %s", rounded(w.wind), w.sunrise.c_str(), w.sunset.c_str());
    lv_obj_set_style_pad_top(ui::label(column_, &font_ui_22, text), 8, 0);

    lv_obj_t *strip = ui::box(column_);
    lv_obj_set_size(strip, lv_pct(100), 108);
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
    lv_obj_t *credit = ui::label(column_, &font_ui_22, "Weather data by Open-Meteo.com");  // asked by their license
    lv_obj_set_style_text_color(credit, lv_color_hex(0x444444), 0);
  }

  static int rounded(float v) { return static_cast<int>(lroundf(v)); }

  // --- Lists ---

  struct List {
    const char *title;
    const feeds::Section &section;
    int rows() const { return section.items.empty() ? 1 : section.items.size(); }  // "Unavailable"
  };

  void showLists(std::initializer_list<List> lists) {
    int total = 0;
    for (const List &l : lists) total += l.rows();
    if (first_ >= total) {  // the new lists are shorter
      first_ = 0;
      before_.clear();
    }
    int shown = fill(lists);
    if (shown < total) {
      lv_obj_del(column_);
      addColumn(kScrollX - 14 - kMargin);
      shown = fill(lists);
    }
    next_ = first_ + shown;
    ui::scroll(
        page_, kScrollX, 14, lv_obj_get_height(page_) - 14, first_, shown, total,
        [](lv_event_t *e) {
          auto *self = static_cast<Dashboard *>(lv_event_get_user_data(e));
          self->first_ = self->before_.empty() ? 0 : self->before_.back();
          if (!self->before_.empty()) self->before_.pop_back();
          self->showBody();
        },
        [](lv_event_t *e) {
          auto *self = static_cast<Dashboard *>(lv_event_get_user_data(e));
          self->before_.push_back(self->first_);
          self->first_ = self->next_;
          self->showBody();
        },
        this);
  }

  // Shows the rows from first_, as many as possible; returns their number.
  int fill(std::initializer_list<List> lists) {
    int index = 0, shown = 0;
    for (const List &l : lists) {
      for (int i = 0; i < l.rows(); i++) {
        if (index++ < first_) continue;
        const uint32_t kept = lv_obj_get_child_cnt(column_);
        if (i == 0 || shown == 0)
          section(l.title, l.section, i);
        else
          row(l.section.items[i]);
        if (overflows() && shown > 0) {
          while (lv_obj_get_child_cnt(column_) > kept) lv_obj_del(lv_obj_get_child(column_, -1));
          return shown;
        }
        shown++;
      }
    }
    return shown;
  }

  // Title of a list and one of its items.
  void section(const char *title, const feeds::Section &s, size_t item) {
    lv_obj_t *head = ui::label(column_, &font_ui_24, (std::string(title) + (s.stale ? " (old)" : "")).c_str());
    lv_obj_set_width(head, lv_pct(100));
    lv_obj_set_style_pad_top(head, 10, 0);
    lv_obj_set_style_pad_bottom(head, 4, 0);
    lv_obj_set_style_border_width(head, 3, 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_left(head, -3, 0);  // LVGL reserves the border on all four sides
    if (item < s.items.size())
      row(s.items[item]);
    else
      ui::label(column_, &font_ui_22, "Unavailable");
  }

  void row(const feeds::Item &item) {
    lv_obj_t *line = ui::box(column_);
    lv_obj_set_width(line, lv_pct(100));
    lv_obj_set_height(line, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(line, 8, 0);
    lv_obj_set_style_border_width(line, 1, 0);
    lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(line, lv_color_hex(0x888888), 0);

    lv_obj_t *title = ui::label(line, &font_ui_24, item.title.c_str());
    lv_obj_set_width(title, lv_pct(100));
    // Two lines at most, only one if the title is short.
    lv_point_t size;
    lv_txt_get_size(&size, item.title.c_str(), &font_ui_24, 0, 0, width_, LV_TEXT_FLAG_NONE);
    const int lineHeight = lv_font_get_line_height(&font_ui_24);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_height(title, size.y > lineHeight ? 2 * lineHeight : lineHeight);
    lv_obj_t *meta = ui::label(line, &font_ui_22, item.meta.c_str());
    lv_label_set_long_mode(meta, LV_LABEL_LONG_DOT);
    lv_obj_set_size(meta, width_ - 40, lv_font_get_line_height(&font_ui_22));
    if (item.text) {  // its text is on the card
      lv_obj_t *icon = ui::label(line, &font_ui_24, "\xEF\x85\x9C");
      lv_obj_add_flag(icon, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_set_style_text_color(icon, lv_color_hex(0x444444), 0);
      lv_obj_align(icon, LV_ALIGN_BOTTOM_RIGHT, -4, 0);
    }

    if (item.url.empty()) return;
    lv_obj_add_flag(line, LV_OBJ_FLAG_CLICKABLE);
    // The item belongs to data_, which only changes when the page is rebuilt.
    lv_obj_set_user_data(line, const_cast<feeds::Item *>(&item));
    lv_obj_add_event_cb(line, onItem, LV_EVENT_CLICKED, this);
  }

  // --- Article ---

  static void onItem(lv_event_t *e) {
    static_cast<Dashboard *>(lv_event_get_user_data(e))
        ->open(*static_cast<feeds::Item *>(lv_obj_get_user_data(lv_event_get_current_target(e))));
  }

  void open(const feeds::Item &item) {
    const auto in = [&](const feeds::Section &s) {
      return !s.items.empty() && &item >= &s.items.front() && &item <= &s.items.back();
    };
    const bool english = in(data_.lobsters) || in(data_.exploited);
    const char *source = in(data_.lobsters)    ? "Lobsters"
                         : in(data_.exploited) ? "CISA, by CIRCL"
                         : in(data_.linuxfr)   ? "LinuxFr.org"
                                               : "CERT-FR";
    article_.reset(new Article(
        root_, item, source, !english,
        [](lv_event_t *e) {
          auto *self = static_cast<Dashboard *>(lv_event_get_user_data(e));
          self->article_->close();
          self->article_.reset();
          if (feeds::revision() != self->revision_) self->reload();  // in the same refresh
        },
        this));
  }

  lv_obj_t *root_, *body_, *status_, *tabs_[TabCount];
  lv_obj_t *page_ = nullptr, *column_ = nullptr;  // in body_: what the tab shows, and its column of text
  std::unique_ptr<Article> article_;
  Tab tab_ = Today;
  int width_ = 0;             // of the column
  int first_ = 0, next_ = 0;  // rows at the top of this page and of the next one
  std::vector<int> before_;   // same for the previous pages
  bool built_ = false;
  uint32_t revision_ = 0;
  feeds::Dashboard data_;
};

}  // namespace

const AppInfo dashboard = {"Dashboard", "\xEF\x87\xAA", []() -> App * { return new Dashboard; }};

}  // namespace apps
