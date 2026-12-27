// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>

#include <memory>
#include <string>

#include "apps.h"
#include "core/off_screen.h"
#include "gps/service.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "mesh/service.h"
#include "page.h"
#include "ui/ui.h"

namespace apps {
namespace {

constexpr uint32_t kCheckMs = 1000, kUpdateMs = 60 * 60000;
constexpr uint32_t kNewsMs = 60000;  // a busy channel must not redraw at every message
constexpr int kBodyY = 66, kLineHeight = 34, kHintHeight = 68;
constexpr int kWidth = 540 - 2 * kMargin;

// Names come from others, and may be longer than the line.
std::string fit(std::string text) {
  const auto fits = [](const std::string &s) {
    return lv_txt_get_width(s.c_str(), s.size(), &font_ui_24, 0, LV_TEXT_FLAG_NONE) <= kWidth;
  };
  if (fits(text)) return text;
  do {
    while ((text.back() & 0xC0) == 0x80) text.pop_back();  // whole UTF-8 characters
    text.pop_back();
  } while (!fits(text + "…"));
  return text + "…";
}

std::string gpsLine(const gps::Status &s) {
  if (s.track.state == gps::Recording::Paused) return "GPS: recording paused";
  if (s.track.state == gps::Recording::Idle) return s.power == gps::Power::Off ? "GPS: off" : "GPS: on, not recording";
  if (s.track.error) return "GPS: the track is not being saved";
  if (s.power == gps::Power::Missing) return "GPS: recording, but the module is silent";
  return s.intervalMin ? format("GPS: every %d min", s.intervalMin) : "GPS: continuous";
}

std::string trackLine(const gps::Track &t) {
  if (!t.points) return "Track: no point yet";
  return format("Track: %u point%s, %.1f km", static_cast<unsigned>(t.points), t.points > 1 ? "s" : "",
                t.distanceM / 1000.f);
}

std::string radioLine() {
  if (!hal::radioWanted()) return "Radio: off";
  const messaging::Status s = messaging::status();
  return !s.radio ? "Radio: missing" : s.consent == messaging::Consent::Granted ? "Radio: on" : "Radio: on, read only";
}

// The image costs nothing once drawn: the text only changes every hour, or when there is news.
class Sleeping : public App {
 public:
  void onInit(lv_obj_t *root) override {
    picture_.reset(new OffPicture(root));
    lv_obj_t *banner = banner_ = offBanner(root, 0);
    lv_obj_set_style_border_width(banner, 3, 0);
    lv_obj_set_style_border_side(banner, LV_BORDER_SIDE_TOP, 0);
    title_ = line(banner, &font_ui_32, 16);
    battery_ = ui::label(banner, &font_ui_32, "");
    lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -kMargin, 16);
    body_ = line(banner, &font_ui_24, kBodyY);
    lv_obj_set_style_text_line_space(body_, kLineHeight - lv_font_get_line_height(&font_ui_24), 0);
    lv_obj_align(ui::label(banner, &font_ui_24, "Hold the side button 1 second to wake"), LV_ALIGN_BOTTOM_LEFT, kMargin,
                 -20);
    knowsSince_ = rtc::now(&since_);
    write();
  }

  void onUpdate() override {
    if (lv_tick_elaps(checkedAt_) < kCheckMs) return;
    checkedAt_ = lv_tick_get();
    const bool isNews = news() != news_ && (!hadNews_ || lv_tick_elaps(newsAt_) >= kNewsMs);
    if (isNews) {
      hadNews_ = true;
      newsAt_ = checkedAt_;
    }
    if (isNews || lv_tick_elaps(writtenAt_) >= kUpdateMs) write();
  }

 private:
  static lv_obj_t *line(lv_obj_t *parent, const lv_font_t *font, int y) {
    lv_obj_t *l = ui::label(parent, font, "");
    lv_obj_set_pos(l, kMargin, y);
    return l;
  }

  static std::string news() {
    const gps::Status s = gps::status();
    return format("%d %d %d %d", messaging::unread(), static_cast<int>(s.track.state), s.track.error != nullptr,
                  s.power == gps::Power::Missing);
  }

  void write() {
    writtenAt_ = lv_tick_get();
    news_ = news();
    tm now;
    const bool knowsNow = rtc::now(&now);
    char text[40];
    std::string title = "Sleeping", card = hal::status().sd ? "SD card: OK" : "SD card: none";
    if (knowsSince_ && knowsNow) {
      const bool today = now.tm_yday == since_.tm_yday && now.tm_year == since_.tm_year;
      strftime(text, sizeof text, today ? " since %H:%M" : " since %d %b", &since_);
      title += text;
      strftime(text, sizeof text, " · Updated %H:%M", &now);
      card += text;
    }
    ui::setText(title_, title.c_str());

    const hal::Battery b = hal::battery();
    ui::setText(battery_,
                b.valid ? format("%s%d %%", b.milliamps > 0 ? LV_SYMBOL_CHARGE " " : "", b.percent).c_str() : "");

    const gps::Status g = gps::status();
    const int unread = messaging::unread();
    std::string body = gpsLine(g) + "\n";
    int lines = 3;
    if (g.track.state != gps::Recording::Idle) body += trackLine(g.track) + "\n", lines++;
    body += radioLine() + "\n";
    if (unread) body += fit(format("MeshCore: %d unread, last: ", unread) + messaging::lastSender()) + "\n", lines++;
    ui::setText(body_, (body + card).c_str());
    lv_obj_set_height(banner_, kBodyY + lines * kLineHeight + kHintHeight);
  }

  std::unique_ptr<OffPicture> picture_;
  lv_obj_t *title_ = nullptr, *battery_ = nullptr, *body_ = nullptr, *banner_ = nullptr;
  tm since_ = {};
  bool knowsSince_ = false, hadNews_ = false;
  std::string news_;
  uint32_t writtenAt_ = 0, checkedAt_ = 0, newsAt_ = 0;
};

}  // namespace

const AppInfo sleeping = {"Sleeping", nullptr, []() -> App * { return new Sleeping; }, true};

}  // namespace apps
