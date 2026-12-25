#include <stdarg.h>
#include <stdio.h>

#include <memory>
#include <string>

#include "apps.h"
#include "core/off_screen.h"
#include "gps/service.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "mesh/service.h"
#include "ui/ui.h"

namespace apps {
namespace {

constexpr uint32_t kCheckMs = 1000, kUpdateMs = 60 * 60000;
constexpr uint32_t kNewsMs = 60000;  // a busy channel must not redraw at every message
constexpr int kMargin = 24, kHeight = 236;

std::string format(const char *pattern, ...) {
  char text[64];
  va_list args;
  va_start(args, pattern);
  vsnprintf(text, sizeof text, pattern, args);
  va_end(args);
  return text;
}

std::string gpsLine(const gps::Status &s) {
  if (s.track.state == gps::Recording::Paused) return "GPS: recording paused";
  if (s.track.state == gps::Recording::Idle) return s.power == gps::Power::Off ? "GPS: off" : "GPS: on, not recording";
  if (s.track.error) return "GPS: the track is not being saved";
  if (s.power == gps::Power::Missing) return "GPS: recording, but the module is silent";
  const std::string mode = s.intervalMin ? format("every %d min", s.intervalMin) : "continuous";
  return "GPS: " + mode + (s.track.points ? format(", %.1f km", s.track.distanceM / 1000.f) : ", no point yet");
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
    lv_obj_t *banner = offBanner(root, kHeight);
    lv_obj_set_style_border_width(banner, 3, 0);
    lv_obj_set_style_border_side(banner, LV_BORDER_SIDE_TOP, 0);
    title_ = line(banner, &font_ui_32, 16);
    battery_ = ui::label(banner, &font_ui_32, "");
    lv_obj_align(battery_, LV_ALIGN_TOP_RIGHT, -kMargin, 16);
    gps_ = line(banner, &font_ui_24, 66);
    radio_ = line(banner, &font_ui_24, 100);
    card_ = line(banner, &font_ui_24, 134);
    ui::setText(line(banner, &font_ui_24, 184), "Hold the side button 1 second to wake");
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
    ui::setText(card_, card.c_str());

    const hal::Battery b = hal::battery();
    ui::setText(battery_, b.valid ? format("%s%d %%", b.milliamps > 0 ? LV_SYMBOL_CHARGE " " : "", b.percent).c_str() : "");
    ui::setText(gps_, gpsLine(gps::status()).c_str());
    const int unread = messaging::unread();
    ui::setText(radio_, (radioLine() + (unread ? format(" · %d unread", unread) : "")).c_str());
  }

  std::unique_ptr<OffPicture> picture_;
  lv_obj_t *title_ = nullptr, *battery_ = nullptr, *gps_ = nullptr, *radio_ = nullptr, *card_ = nullptr;
  tm since_ = {};
  bool knowsSince_ = false, hadNews_ = false;
  std::string news_;
  uint32_t writtenAt_ = 0, checkedAt_ = 0, newsAt_ = 0;
};

}  // namespace

const AppInfo sleeping = {"Sleeping", nullptr, []() -> App * { return new Sleeping; }, true};

}  // namespace apps
