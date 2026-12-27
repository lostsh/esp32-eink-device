// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gps/service.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "apps.h"
#include "core/app_manager.h"
#include "gps/geo.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "hike.h"
#include "hike/service.h"
#include "mesh/service.h"
#include "page.h"
#include "ui/scroll.h"
#include "ui/ui.h"

namespace apps {
namespace {

using messaging::Consent;
using messaging::Conversation;
using messaging::Message;
using State = messaging::State;
using Mode = gps::Recording;

constexpr int kColumn = 300;
constexpr int kRowHeight = 108;
constexpr int kMapTop = 284, kMapHeight = 196, kLegendHeight = 34;

constexpr uint32_t kHideTimeMs = 5 * 60000;  // no time beats a wrong time, as in the title bar
constexpr uint32_t kOldS = 5 * 60;           // an older position says its age when it is sent

constexpr char kNothing[] = "–";

unsigned u(uint32_t value) { return value; }

Quantity duration(uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  if (minutes >= 100 * 60) return {format("%u", minutes / 60), "h"};
  return {format("%u:%02u", minutes / 60, minutes % 60), ""};
}

// Usual ranging error of a single-frequency receiver times the geometry: an order of magnitude, hence the few steps.
std::string accuracy(float hdop) {
  if (hdop <= 0) return "unknown";
  for (const int step : {5, 10, 20, 50, 100})
    if (hdop * 4 <= step) return format("about %d m", step);
  return "over 100 m";
}

const char *signalName(int db) { return db >= 35 ? "good" : db >= 25 ? "fair" : db > 0 ? "weak" : "none"; }

std::string gap(long seconds) {
  const long s = labs(seconds);
  if (s < 60) return format("%ld s", s);
  if (s < 3600) return format("%ld min %02ld s", s / 60, s % 60);
  if (s < 86400) return format("%ld h %02ld min", s / 3600, s % 3600 / 60);
  return format("%ld day%s", s / 86400, s < 2 * 86400 ? "" : "s");
}

class Gps : public Page {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    lv_obj_update_layout(root);  // its height is used to place the elements
    status_ = gps::status();
    if (hike::guide().route != hike::State::None || !hike::mapFile().empty())
      view_ = View::Hike;
    else if (recording())
      view_ = View::Track;
    build();
  }

  // Gestures only change the state: the page is rebuilt here, once.
  void onUpdate() override {
    if (view_ == View::Hike && !stale_) {
      hike_->onUpdate();
      if (hike_->next() == Tab::Hike) return;
      hal::requestQualityRefresh();  // from a map in grays to a white page
      go(static_cast<View>(hike_->next()));
      return;
    }
    if (stale_) return build();
    // Unless the gesture has already redrawn the page.
    const bool force = released() && lv_tick_elaps(drawnAt_) >= untouched_;
    const uint32_t untouched = untouched_;
    if (!force && lv_tick_elaps(checkedAt_) < kCheckMs) return;
    checkedAt_ = lv_tick_get();
    status_ = gps::status();
    // Long hike with nobody looking: one refresh per point, once it is saved.
    if (!force && untouched >= kLeftAfterMs && status_.intervalMin && shownPower_ == gps::Power::Resting &&
        (status_.power == gps::Power::Starting || status_.power == gps::Power::On))
      return;
    if (signature() != drawn_) return build();
    if (!force && lv_tick_elaps(drawnAt_) < (untouched < kLeftAfterMs ? kLookedMs : kLeftMs)) return;
    fill();
    apply(force);
  }

  bool busy() const override { return stale_ || touched_ || (view_ == View::Hike && hike_->busy()); }

 private:
  enum class View { Hike, Track, Position, Time, Interval, Stop, Recipients, Message };  // the tabs first
  enum class Layout { Off, Search, Missing, Fix };

  // --- Update ---

  Layout layout() const {
    if (status_.power == gps::Power::Off) return Layout::Off;
    if (status_.power == gps::Power::Missing) return Layout::Missing;
    return hasPosition() ? Layout::Fix : Layout::Search;
  }
  bool hasPosition() const { return status_.fix.valid || status_.fixAgeS != UINT32_MAX; }
  bool recording() const { return status_.track.state != Mode::Idle; }
  bool resting() const { return status_.power == gps::Power::Resting; }
  // Paused during a long hike, the GPS rests without a next point.
  bool paused() const { return status_.track.state == Mode::Paused; }
  bool hiking() const { return status_.intervalMin && recording(); }

  // What decides which elements are on the page: when it changes, the page is rebuilt at once.
  // Everything else only changes the text of existing labels.
  std::string signature() const {
    const gps::Track &t = status_.track;
    switch (view_) {
      case View::Hike:
        break;
      case View::Position:
        return format("P%d %d", static_cast<int>(layout()), resting());
      case View::Track:
        return format("T%d %d %d %d ", static_cast<int>(t.state), status_.intervalMin,
                      status_.power == gps::Power::Missing, gps::powerShared()) +
               t.file + (t.error ? t.error : "");
      case View::Time: {
        time_t unused;
        return format("C%d %d", status_.power == gps::Power::Off, gps::satelliteTime(&unused));
      }
      case View::Interval:
        return format("I%d", gps::powerShared());
      case View::Stop:
        return format("S%d %d %d %d", recording(), resting(), t.points > 0, t.error != nullptr);
      case View::Recipients:
        return format("R%d", messageBlocked() != nullptr);
      case View::Message:
        return format("M%d", sent_ ? static_cast<int>(sentState()) : -1);
    }
    return "";
  }

  void build() {
    status_ = gps::status();
    if (view_ == View::Stop && !recording()) view_ = View::Track;
    stale_ = touched_ = false;
    checkedAt_ = lv_tick_get();
    drawn_ = signature();
    lv_obj_clean(root_);
    pending_.clear();
    shownTrack_ = {};
    distance_ = duration_ = ascent_ = extra_ = {};
    detail_ = note_ = map_ = legend_ = back_ = heading_ = nullptr;
    switch (view_) {
      case View::Hike:
        if (!hike_) hike_.reset(new Hike);
        return hike_->onInit(root_);
      case View::Position:
        buildPosition();
        break;
      case View::Track:
        buildTrack();
        break;
      case View::Time:
        buildTime();
        break;
      case View::Interval:
        buildInterval();
        break;
      case View::Stop:
        buildStop();
        break;
      case View::Recipients:
        buildRecipients();
        break;
      case View::Message:
        buildMessage();
        break;
    }
    fill();
    apply(true);
    drawnAt_ = lv_tick_get();
  }

  void fill() {
    if (view_ == View::Position) fillPosition();
    if (view_ == View::Track) fillTrack();
    if (view_ == View::Time) fillTime();
  }

  void apply(bool force) {
    force |= worthARefresh();
    if (!force) return pending_.clear();
    if (Page::apply()) {
      shownPower_ = status_.power;
      drawnAt_ = lv_tick_get();
    }
    if (map_) loadMap();
  }

  void go(View view) {
    view_ = view;
    notice_.clear();
    stale_ = true;
  }

  // "14:32", which stays true without a refresh; otherwise nothing.
  // The minute does not flicker when the estimate moves by a few seconds.
  static std::string clock(int64_t offsetS, time_t &kept) {
    time_t now;
    if (!deviceTime(&now)) return "";
    const time_t at = now + offsetS;
    if (labs(static_cast<long>(at - kept)) > 20) kept = at;
    return local(kept, "%H:%M");
  }
  std::string nextPoint() {
    const std::string at = clock(status_.nextPointS, nextAt_);
    return at.empty() ? format("within %u min", u((status_.nextPointS + 59) / 60)) : "at " + at;
  }
  // Without a clock the minutes left change all the time, but "within" stays true.
  bool countdown() const {
    time_t unused;
    return resting() && !deviceTime(&unused);
  }
  // A time alone would be taken for today's.
  static const char *timePattern(uint32_t age) { return age < 12 * 3600 ? "at %H:%M" : "on %d %b at %H:%M"; }
  std::string lastFix() {
    const uint32_t age = status_.fixAgeS;
    if (!clock(-static_cast<int64_t>(age), fixAt_).empty()) return local(fixAt_, timePattern(age));
    return age < 60 ? "just now" : elapsed(age) + " ago";
  }

  // --- Elements ---

  template <void (Gps::*Action)()>
  static void on(lv_event_t *e) {
    (static_cast<Gps *>(lv_event_get_user_data(e))->*Action)();
  }
  template <View Target>
  void open() {
    go(Target);
  }

  // Last button of a page with tabs, and the one above.
  int bottom(int row = 0) const { return bodyHeight() - 16 - 76 - row * 92; }

  // Title of a page with, on the right, a detail that changes.
  void headline(const char *title, bool filled) {
    lv_obj_t *dot = ui::box(root_);
    lv_obj_set_size(dot, 22, 22);
    lv_obj_set_pos(dot, kMargin, 26);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(dot, 4, 0);
    lv_obj_set_style_bg_color(dot, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dot, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    dot_ = dot;
    filled_ = filled;
    title_ = text(&font_ui_32, title, kMargin + 36, 16);
    detail_ = ui::label(root_, &font_ui_24, "");
    lv_obj_align(detail_, LV_ALIGN_TOP_RIGHT, -kMargin, 24);
    rule(68, 3);
  }

  // What went wrong, impossible to miss: takes the place of the headline.
  void banner(const std::string &content) {
    lv_obj_t *b = ui::box(root_);
    lv_obj_set_size(b, 540, 71);
    lv_obj_set_style_bg_color(b, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_t *l = ui::label(b, &font_ui_24, content.c_str());
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_width(l, kInner);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, kMargin, 0);
  }

  void tabs() {
    Page::tabs(static_cast<Tab>(view_),
               [](lv_event_t *e) { static_cast<Gps *>(lv_event_get_user_data(e))->go(static_cast<View>(tabOf(e))); });
  }

  // --- Position ---

  void buildPosition() {
    tabs();
    switch (layout()) {
      case Layout::Off: {
        lv_obj_align(ui::label(root_, &font_icons_96, apps::gps.icon), LV_ALIGN_TOP_MID, 0, 110);
        lv_obj_align(ui::label(root_, &font_ui_32, "The GPS is off"), LV_ALIGN_TOP_MID, 0, 250);
        lv_obj_t *help = paragraph(
            "Turn it on outside, when you need it: it uses a lot of battery.\n\n"
            "It stays on when you leave this app, until you turn it off here.",
            320);
        lv_obj_set_style_text_align(help, LV_TEXT_ALIGN_CENTER, 0);
        button("Turn on the GPS", on<&Gps::turnOn>, bottom(), true);
        return;
      }
      case Layout::Missing:
        headline("The GPS does not answer", false);
        paragraph(
            "Its module is powered but silent.\n\nTurn it off, wait a few seconds, then turn it on again. "
            "If nothing changes, restart the device.",
            96);
        button("Turn off the GPS", on<&Gps::turnOff>, bottom());
        return;
      case Layout::Search:
        headline("Searching", false);
        distance_ = field("Satellites heard", kMargin, 88, &font_digits_72);
        extra_ = field("Signal", kColumn, 88, &font_ui_32);
        lv_obj_set_y(lv_obj_get_parent(extra_.value), 88 + 38 + 53 - 41);  // same baseline as the big digits
        rule(204);
        note_ = paragraph("", 226);
        addPowerButtons();
        return;
      case Layout::Fix:
        headline("", true);
        latitude_ = field("Latitude", kMargin, 88, &font_digits_72).value;
        longitude_ = field("Longitude", kMargin, 200, &font_digits_72).value;
        rule(314);
        altitude_ = field("Altitude", kMargin, 332, &font_digits_48);
        speed_ = field("Speed", kColumn, 332, &font_digits_48);
        accuracy_ = field("Accuracy", kMargin, 428, &font_ui_32).value;
        heading_ = field("Heading", kColumn, 428, &font_ui_32).value;
        note_ = text(&font_ui_24, "", kMargin, 536);
        button("Send my position…", on<&Gps::openRecipients>, bottom(1));
        addPowerButtons();
    }
  }

  void addPowerButtons() {
    if (!resting()) return void(button("Turn off the GPS", on<&Gps::turnOff>, bottom()));
    button("Locate now", on<&Gps::turnOn>, bottom(), false, kMargin, 238);
    button("Turn off GPS", on<&Gps::turnOff>, bottom(), false, kMargin + 254, 238);
  }

  void fillPosition() {
    if (layout() == Layout::Search) fillSearch();
    if (layout() == Layout::Fix) fillFix();
  }

  void fillSearch() {
    const uint32_t minutes = status_.searchingS / 60;
    put(title_, resting() ? "Resting" : "Searching");
    put(detail_,
        !resting() ? elapsed(status_.searchingS)
        : paused() ? "recording paused"
                   : "next try " + nextPoint(),
        countdown());
    put(distance_.value, std::to_string(status_.satellitesSeen));
    put(extra_.value, signalName(status_.bestSignalDb));
    if (resting())
      return put(note_, paused() ? "No position yet. The GPS is off during the pause."
                                 : "No position yet. The GPS is off until the next try.");
    if (status_.power == gps::Power::Starting) return put(note_, "The GPS is starting.");
    if (minutes >= 3 && !status_.satellitesSeen)
      return put(note_,
                 "Nothing is heard: the GPS does not work indoors, and hardly behind a window.\n\n"
                 "Go outside, away from walls, with the screen facing the sky.");
    put(note_,
        "Go outside, with a wide view of the sky, and stay still.\n\n"
        "Each time the GPS is turned on, finding the position takes at least half a minute, and can take several "
        "under trees or between buildings. It does not work indoors.");
  }

  // Noise moves a still position by a few metres: the digits only follow real moves.
  void settle(const gps::Fix &fix) {
    float east, north;
    geo::offset(shown_.latitude, shown_.longitude, fix.latitude, fix.longitude, east, north);
    const float climbed = fabsf(fix.altitudeM - shown_.altitudeM);
    const float altitude = !shown_.hasAltitude || climbed >= 3 ? fix.altitudeM : shown_.altitudeM;
    if (!shown_.valid || fix.speedKmh > 0 || hypotf(north, east) > 15) shown_ = fix;
    shown_.valid = true;
    shown_.hasAltitude = fix.hasAltitude;
    shown_.altitudeM = altitude;
  }

  void fillFix() {
    const gps::Fix &fix = status_.fix;
    settle(fix);
    put(title_, fix.valid ? "Position found" : resting() ? "Resting" : hiking() ? "Searching" : "Signal lost");
    put(detail_,
        resting()   ? paused() ? "recording paused" : "next point " + nextPoint()
          : fix.valid ? format("%d satellites", status_.satellitesUsed)
                    : format("%d heard", status_.satellitesSeen),
        fix.valid || countdown());
    if (filled_ != fix.valid) lv_obj_set_style_bg_opa(dot_, (filled_ = fix.valid) ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    put(latitude_, format("%.5f°", shown_.latitude));
    put(longitude_, format("%.5f°", shown_.longitude));
    put(altitude_, fix.hasAltitude ? Quantity{metres(shown_.altitudeM), "m"} : Quantity{kNothing, ""});
    put(speed_, fix.valid ? Quantity{format("%.1f", fix.speedKmh), "km/h"} : Quantity{kNothing, ""});
    put(accuracy_, fix.valid ? accuracy(fix.hdop) : "unknown");
    put(heading_, headingName(), true);
    put(note_, fix.valid ? "" : "Position received " + lastFix());
  }

  // Without a compass, the direction is only known from the movement.
  std::string headingName() const {
    const gps::Fix &fix = status_.fix;
    return !fix.valid ? "unknown" : fix.hasCourse && fix.speedKmh > 0 ? cardinal(fix.courseDeg) : "not moving";
  }

  void turnOn() {
    gps::turnOn();
    acted();
    stale_ = true;
  }
  void turnOff() {
    if (pressedTwice()) return;
    if (recording()) return go(View::Stop);
    gps::turnOff();
    stale_ = true;
  }

  // --- Track ---

  void buildTrack() {
    const gps::Track &t = status_.track;
    tabs();
    if (!notice_.empty())
      banner(notice_);
    else if (t.error)
      banner(recording() ? std::string(t.error) + ": nothing is being saved" : loss());
    else if (recording() && status_.power == gps::Power::Missing)
      banner("The GPS does not answer: nothing is being saved");
    else if (recording())
      headline(t.state == Mode::Active ? "Recording" : "Paused", t.state == Mode::Active);
    else
      headline(t.file.empty() ? "Record a track" : "Track saved", false);

    if (notResumed()) {
      paragraph("What was recorded before is on the SD card:\n" + t.file +
                    "\n\nTouch New recording to record the rest of the way, in another file.",
                96);
    } else if (!recording() && t.file.empty()) {
      paragraph(
          "Your path is saved on the SD card as a GPX file, which any map app on a phone or a computer can open.\n\n"
          "The recording goes on when you leave this app.\n\n"
          "Keep the device at the top of your bag: the GPS needs to see the sky.",
          96);
    } else {
      distance_ = field("Distance", kMargin, 82, &font_digits_72);
      duration_ = field("Duration, h:min", kColumn, 82, &font_digits_72);
      ascent_ = field("Ascent", kMargin, 190, &font_digits_48);
      if (recording() && !status_.intervalMin)
        speed_ = field("Speed", kColumn, 190, &font_digits_48);
      else
        extra_ = field("Points", kColumn, 190, &font_digits_48);
      addMap();
      const int y = kMapTop + kMapHeight + kLegendHeight + 8;
      if (recording()) {
        caption(paused() ? "Start, from the pause" : "Back to the start", kMargin,
                y);  // the current position is not followed
        back_ = text(&font_ui_24, kNothing, kMargin, y + 30);
        if (!status_.intervalMin) {
          caption("Heading", kColumn, y);
          heading_ = text(&font_ui_24, "", kColumn, y + 30);
        }
      } else {
        caption("File on the SD card", kMargin, y);
        line(&font_ui_24, t.file, kMargin, y + 32, kInner);
      }
    }
    addIntervalButton();
    if (!recording())
      return void(button(t.file.empty() ? "Start recording" : "New recording", on<&Gps::start>, bottom(), true));
    const bool active = t.state == Mode::Active;
    button(active ? "Pause" : "Resume", active ? on<&Gps::pause> : on<&Gps::resume>, bottom(), !active, kMargin, 238);
    button("Stop…", on<&Gps::askToStop>, bottom(), false, kMargin + 254, 238);
  }

  bool notResumed() const { return status_.track.notResumed() && !status_.track.file.empty(); }
  std::string loss() const {
    const gps::Track &t = status_.track;
    if (notResumed()) return std::string(t.error) + ": the recording has stopped";
    return std::string(t.error) +
           (t.file.empty() ? ": the track is not saved" : ": the end of the track may be missing");
  }

  void addIntervalButton() {
    lv_obj_t *b = button("", on<&Gps::open<View::Interval>>, bottom(1));
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_style_text_font(l, &font_ui_24, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    std::string label = status_.intervalMin ? format("Recording mode: every %d min…", status_.intervalMin)
                                            : "Recording mode: continuous…";
    if (status_.intervalMin && gps::powerShared()) label += "\nThe radio is on: little battery saved";
    lv_label_set_text(l, label.c_str());
  }

  void fillTrack() {
    const gps::Track &t = status_.track;
    if (notResumed() || (!recording() && t.file.empty())) return;
    put(distance_, distance(t.distanceM));
    put(duration_, duration(t.durationS), resting());
    put(ascent_, {std::to_string(t.ascentM), "m"});
    put(extra_.value, std::to_string(t.points));
    put(extra_.caption, status_.missedPoints ? format("Points, %u missed", u(status_.missedPoints)) : "Points");
    if (!recording()) return;
    if (!status_.intervalMin) {
      put(speed_, status_.fix.valid ? Quantity{format("%.1f", status_.fix.speedKmh), "km/h"} : Quantity{kNothing, ""});
      put(heading_, status_.fix.valid && status_.fix.hasCourse ? headingName() : kNothing, true);
    }
    std::string detail;
    if (t.state == Mode::Active && resting())
      detail = (countdown() ? "a point " : "next point ") + nextPoint();  // short enough for "within 20 min"
    else if (t.state == Mode::Active && !status_.fix.valid)
      detail = "waiting for a position";
    put(detail_, detail, countdown());
  }

  void start() {
    const gps::Result result = gps::start();
    acted();
    notice_ = result == gps::Result::Ok ? "" : gps::describe(result);
    stale_ = true;
  }
  void pause() {
    if (pressedTwice()) return;
    gps::pause();
    acted();
    stale_ = true;
  }
  void resume() {
    if (pressedTwice()) return;
    gps::resume();
    acted();
    stale_ = true;
  }

  void askToStop() {
    if (!pressedTwice()) go(View::Stop);
  }

  // --- Shape of the track, north up ---

  void addMap() {
    rule(kMapTop - 6);
    map_ = ui::box(root_);
    lv_obj_set_size(map_, kInner, kMapHeight);
    lv_obj_set_pos(map_, kMargin, kMapTop);
    lv_obj_add_event_cb(
        map_, [](lv_event_t *e) { static_cast<Gps *>(lv_event_get_user_data(e))->drawMap(e); }, LV_EVENT_DRAW_MAIN,
        this);
    legend_ = ui::box(root_);
    lv_obj_set_size(legend_, kInner, kLegendHeight);
    lv_obj_set_pos(legend_, kMargin, kMapTop + kMapHeight);
    lv_obj_add_event_cb(
        legend_, [](lv_event_t *e) { static_cast<Gps *>(lv_event_get_user_data(e))->drawLegend(e); },
        LV_EVENT_DRAW_MAIN, this);
    trail_.clear();
    scale_ = 0;
  }

  void loadMap() {
    if (shownTrack_.points == status_.track.points && shownTrack_.file == status_.track.file) return;
    shownTrack_ = status_.track;
    const std::vector<gps::Point> shape = gps::shape(400);
    if (shape.empty()) return;

    float west = 0, east = 0, south = 0, north = 0;
    for (const gps::Point &p : shape) {
      west = std::min(west, p.eastM), east = std::max(east, p.eastM);
      south = std::min(south, p.northM), north = std::max(north, p.northM);
    }
    // At least 100 m across: the noise of a short walk must not fill the page.
    constexpr int kEdge = 14;
    const float scale = std::min((kInner - 2 * kEdge) / std::max(east - west, 100.f),
                                 (kMapHeight - 2 * kEdge) / std::max(north - south, 100.f));
    std::vector<Spot> trail;
    const auto project = [&](float eastM, float northM, bool gap) {
      const Spot s = {static_cast<lv_coord_t>(lroundf(kInner / 2 + (eastM - (west + east) / 2) * scale)),
                      static_cast<lv_coord_t>(lroundf(kMapHeight / 2 - (northM - (south + north) / 2) * scale)), gap};
      if (trail.empty() || gap || s.x != trail.back().x || s.y != trail.back().y) trail.push_back(s);
    };
    for (const gps::Point &p : shape) project(p.eastM, p.northM, p.gap);
    if (trail != trail_) {
      trail_ = std::move(trail);
      lv_obj_invalidate(map_);
    }
    if (scale != scale_) {
      scale_ = scale;
      lv_obj_invalidate(legend_);
    }
    if (!back_) return;
    const gps::Point &here = shape.back();
    const float away = hypotf(here.eastM, here.northM);
    ui::setText(back_, away < 30 ? "you are there"
                                 : (roughly(away).text() + " " +
                                    cardinal(atan2f(-here.eastM, -here.northM) * 180 / static_cast<float>(M_PI)))
                                       .c_str());
  }

  void drawMap(lv_event_t *e) const {
    lv_draw_ctx_t *context = lv_event_get_draw_ctx(e);
    const int x = map_->coords.x1, y = map_->coords.y1;
    if (trail_.empty()) return write(context, "The path will appear here.", x + 100, y + kMapHeight / 2 - 14, 300);
    for (size_t i = 1; i < trail_.size(); i++)
      if (!trail_[i].gap)
        stroke(context, x + trail_[i - 1].x, y + trail_[i - 1].y, x + trail_[i].x, y + trail_[i].y, 5);
    spot(context, x + trail_.front().x, y + trail_.front().y, false);
    if (trail_.size() > 1) spot(context, x + trail_.back().x, y + trail_.back().y, true);
  }

  void drawLegend(lv_event_t *e) const {
    if (!scale_) return;
    lv_draw_ctx_t *context = lv_event_get_draw_ctx(e);
    const int x = legend_->coords.x1, y = legend_->coords.y1 + 4, middle = y + 14;
    write(context, "N", x, y);
    stroke(context, x + 28, middle + 10, x + 28, middle - 9, 3);
    stroke(context, x + 28, middle - 10, x + 22, middle - 3, 3);
    stroke(context, x + 28, middle - 10, x + 34, middle - 3, 3);

    int metres = 10;
    for (const int step : {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000})
      if (step * scale_ <= 110) metres = step;
    const int left = x + 60, right = left + static_cast<int>(lroundf(metres * scale_));
    stroke(context, left, middle, right, middle, 3);
    stroke(context, left, middle - 6, left, middle + 6, 3);
    stroke(context, right, middle - 6, right, middle + 6, 3);
    write(context, metres < 1000 ? format("%d m", metres) : format("%d km", metres / 1000), right + 10, y);

    spot(context, x + 300, middle, false);
    write(context, "start", x + 318, y);
    spot(context, x + 400, middle, true);
    write(context, paused() ? "pause" : recording() ? "you" : "end", x + 418, y);
  }

  // --- Time ---

  void buildTime() {
    time_t utc;
    const bool reliable = gps::satelliteTime(&utc), off = status_.power == gps::Power::Off;
    tabs();
    caption("Satellite time", kMargin, 24);
    satellite_ = text(&font_digits_72, "", kMargin, 62);
    satelliteDate_ = text(&font_ui_32, "", kColumn - 40, 78);
    rule(144);
    caption("Time of this device", kMargin, 168);
    device_ = text(&font_digits_72, "", kMargin, 206);
    deviceDate_ = text(&font_ui_32, "", kColumn - 40, 222);
    rule(288);
    caption("This device is", kMargin, 312);
    gap_ = text(&font_ui_32, "", kMargin, 344);
    paragraph(!notice_.empty() ? notice_
              : reliable
                  ? "Synchronize sets the clock of this device to the satellite time. It never happens by itself."
              : hiking() ? "During a long hike, the GPS turns off as soon as a point is saved. Synchronize before or "
                           "after the recording."
              : off      ? "Turn on the GPS, outside, to receive the time."
                         : "The time has not been received yet. It comes a few seconds after the position.",
              412);
    if (off && !reliable) return void(button("Turn on the GPS", on<&Gps::turnOn>, bottom(), true));
    lv_obj_t *b = button("Synchronize", on<&Gps::synchronize>, bottom(), reliable);
    if (reliable) return;
    lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_color(b, lv_color_hex(0x888888), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(0x888888), 0);
  }

  void fillTime() {
    const bool hidden = lv_disp_get_inactive_time(nullptr) >= kHideTimeMs;
    const auto show = [&](lv_obj_t *value, lv_obj_t *date, bool known, time_t t, const char *missing) {
      put(value, known && !hidden ? local(t, "%H:%M") : kNothing);
      put(date, !known ? missing : hidden ? "touch to show" : local(t, "%d %b %Y"));
    };
    time_t satellite = 0, device = 0;
    const bool received = gps::satelliteTime(&satellite), set = deviceTime(&device);
    show(satellite_, satelliteDate_, received, satellite, "not received");
    show(device_, deviceDate_, set, device, "not set");
    if (!received || !set) return put(gap_, set ? kNothing : "not set");
    // Both clocks tick at different moments: one second more or less means nothing.
    const long behind = satellite - device;
    if (labs(behind - gapS_) > 1) gapS_ = behind;
    put(gap_, labs(gapS_) <= 1 ? "on time" : gap(gapS_) + (gapS_ > 0 ? " slow" : " fast"));
  }

  void synchronize() {
    time_t utc;
    notice_ = gps::satelliteTime(&utc) && rtc::setUtc(utc) ? "Done: the clock was set to the satellite time."
                                                           : "The clock could not be set.";
    gapS_ = 0;
    stale_ = true;
  }

  // --- Long hike ---

  void buildInterval() {
    head("Recording mode", on<&Gps::open<View::Track>>);
    int y = kHeadHeight + 8;
    for (const int minutes : gps::kIntervals) {
      const std::string label = minutes ? format("A point every %d min", minutes) : "Continuous";
      lv_obj_t *b = button(label.c_str(), onInterval, y, minutes == status_.intervalMin);
      lv_obj_set_user_data(b, reinterpret_cast<void *>(static_cast<intptr_t>(minutes)));
      y += 92;
    }
    y += 12;
    lv_obj_t *help = paragraph(
        "For long hikes, everything sleeps between two points. Straight lines join them: "
        "the distance comes out shorter.",
        y);
    if (!gps::powerShared()) return;
    lv_obj_update_layout(help);
    y += lv_obj_get_height(help) + 24;
    lv_obj_t *box = ui::box(root_);
    lv_obj_set_pos(box, kMargin, y);
    lv_obj_set_size(box, kInner, LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_t *l = ui::label(box, &font_ui_24,
                            "The radio is on, so the GPS stays powered: turn the radio off in Settings to "
                            "save battery.");
    lv_obj_set_width(l, lv_pct(100));
  }

  static void onInterval(lv_event_t *e) {
    gps::setInterval(
        static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)))));
    static_cast<Gps *>(lv_event_get_user_data(e))->go(View::Track);
  }

  // --- End of the recording ---

  void buildStop() {
    head("Stop recording?", on<&Gps::open<View::Track>>);
    const gps::Track &t = status_.track;
    paragraph(distance(t.distanceM).text() + " in " +
                  (t.durationS < 3600 ? format("%u min", u(t.durationS / 60))
                                      : format("%u h %02u min", u(t.durationS / 3600), u(t.durationS / 60 % 60))) +
                  ".\n\n" +
                  (t.error    ? loss() + "."
                   : t.points ? "The track is saved on the SD card."
                              : "No point has been recorded yet: there is nothing to save.") +
                  " Once stopped, it cannot be continued: for a break, use Pause instead.",
              kHeadHeight + 8);
    const int y = lv_obj_get_height(root_) - 16 - 76;
    // Nothing where the button that opens this page was: a double tap must not stop the recording.
    if (resting()) {  // the GPS is already off, and stays off
      button("Stop", on<&Gps::stopAll>, y - 2 * 92, true);
    } else {
      button("Stop and turn off the GPS", on<&Gps::stopAll>, y - 3 * 92, true);
      button("Stop, keep the GPS on", on<&Gps::stop>, y - 2 * 92);
    }
    button("Keep recording", on<&Gps::open<View::Track>>, y);
  }

  void stop() {
    gps::stop();
    stopped();
  }
  void stopAll() {
    gps::turnOff();
    stopped();
  }
  void stopped() {
    go(View::Track);
    const gps::Track t = gps::status().track;
    if (!t.points && !t.error) notice_ = "Nothing was saved: no point had been recorded yet";
  }

  // --- Sending over MeshCore ---

  const char *messageBlocked() const {
    if (!hal::radioWanted()) return "The radio is off";
    const messaging::Status s = messaging::status();
    return !s.radio                        ? "The radio does not answer"
           : s.consent != Consent::Granted ? "Transmission is not allowed"
                                           : nullptr;
  }

  void openRecipients() {
    firstRow_ = 0;
    go(View::Recipients);
  }

  void buildRecipients() {
    head("Send my position to", on<&Gps::open<View::Position>>);
    const int height = lv_obj_get_height(root_);
    if (const char *reason = messageBlocked()) {
      text(&font_ui_32, reason, kMargin, kHeadHeight + 12, kInner);
      const bool off = !hal::radioWanted();
      paragraph(off ? std::string("Sending needs the MeshCore radio. Turning it on restarts the device") +
                          (recording() ? ". The recording then goes on by itself." : ".")
                : hal::status().radio ? "MeshCore is in read-only mode. Allow transmission there first."
                                      : "Restart the device. If nothing changes, see Settings.",
                kHeadHeight + 72);
      if (off)
        button("Radio settings…", [](lv_event_t *) { app_manager::open(radioPower); }, height - 92);
      else if (hal::status().radio)
        button("Open MeshCore", [](lv_event_t *) { app_manager::open(mesh); }, height - 92);
      return;
    }
    conversations_ = messaging::conversations();
    int y = kHeadHeight;
    const int count = conversations_.size(), shown = rowsShown();
    const bool longer = count > shown;
    const int width = 540 - (longer ? ui::kScrollWidth + 2 * 16 : 0), inner = width - kMargin - (longer ? 0 : kMargin);
    for (int i = firstRow_; i < count && i < firstRow_ + shown; i++, y += kRowHeight) {
      const Conversation &c = conversations_[i];
      lv_obj_t *row = ui::box(root_);
      lv_obj_set_size(row, width, kRowHeight);
      lv_obj_set_pos(row, 0, y);
      lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(row, const_cast<Conversation *>(&c));  // conversations_ only changes with the page
      lv_obj_add_event_cb(row, onRecipient, LV_EVENT_CLICKED, this);
      lv_point_t size;
      lv_txt_get_size(&size, c.name, &font_ui_32, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      const bool wide = size.x > inner;
      line(wide ? &font_ui_24 : &font_ui_32, c.name, kMargin, y + (wide ? 21 : 14), inner);
      caption(c.channel ? "Channel: read by everyone" : format("Contact %s: private", c.key).c_str(), kMargin, y + 62);
      lv_obj_set_width((rule(y + kRowHeight - 1), lv_obj_get_child(root_, -1)), inner);
    }
    ui::scroll(root_, 540 - 16 - ui::kScrollWidth, kHeadHeight, height - kHeadHeight - 16, firstRow_, shown, count,
               on<&Gps::previousRows>, on<&Gps::nextRows>, this);
  }

  int rowsShown() const { return (lv_obj_get_height(root_) - kHeadHeight) / kRowHeight; }

  void previousRows() {
    firstRow_ -= std::min(firstRow_, rowsShown());
    stale_ = true;
  }
  void nextRows() {
    firstRow_ += rowsShown();
    stale_ = true;
  }

  static void onRecipient(lv_event_t *e) {
    auto *self = static_cast<Gps *>(lv_event_get_user_data(e));
    if (self->stale_) return;
    self->peer_ = *static_cast<Conversation *>(lv_obj_get_user_data(lv_event_get_current_target(e)));
    self->compose();
    self->sent_ = 0;
    self->go(View::Message);
  }

  // Frozen when the page opens: what is shown is what is sent. The coordinates come first, to be
  // copied into any map; LVGL would also break them at the decimal point further in the line.
  void compose() {
    status_ = gps::status();
    const gps::Fix &fix = status_.fix;
    const uint32_t age = status_.fixAgeS;
    time_t now;
    const bool dated = gps::satelliteTime(&now) || deviceTime(&now);  // the clock of the device may be wrong
    text_ = format("%.5f, %.5f (my ", fix.latitude, fix.longitude) + (age < kOldS ? "position" : "last known position");
    if (age >= kOldS || (!dated && age >= 60)) text_ += ", " + elapsed(age) + " ago";
    if (dated) text_ += (age < kOldS ? " " : ", ") + local(now - age, timePattern(age));
    if (fix.hasAltitude) text_ += ", altitude " + metres(fix.altitudeM) + " m";
    text_ += ")";
  }

  State sentState() const {
    if (messaging::revision() != sentRevision_) {
      sentRevision_ = messaging::revision();
      for (const Message &m : messaging::messages(peer_.id))
        if (m.id == sent_) sentState_ = m.state;
    }
    return sentState_;
  }

  void buildMessage() {
    head("Send my position", on<&Gps::openRecipients>);
    int y = kHeadHeight + 8;
    caption(sent_ ? "Text sent to" : "This exact text will be sent to", kMargin, y);
    line(&font_ui_24, peer_.name, kMargin, y + 30, kInner);
    y += 42;
    lv_obj_t *box = ui::box(root_);
    lv_obj_set_pos(box, kMargin, y + 36);
    lv_obj_set_size(box, kInner, LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 18, 0);
    lv_obj_set_width(ui::label(box, &font_ui_32, text_.c_str()), lv_pct(100));
    lv_obj_update_layout(box);
    y += 36 + lv_obj_get_height(box) + 28;

    const int last = lv_obj_get_height(root_) - 92;
    const std::string audience =
        peer_.channel
            ? "This channel is public: anyone within radio range, or further through repeaters, can read where you are."
            : std::string("Only ") + peer_.name + " can read it.";
    if (!sent_) {
      if (!notice_.empty()) {
        text(&font_ui_32, "Not sent", kMargin, y);
        paragraph(notice_ + ".", y + 48);
      } else {
        paragraph(audience, y);
      }
      button("Send", on<&Gps::send>, last - 92, true);
      button("Cancel", on<&Gps::open<View::Position>>, last);
      return;
    }
    const State state = sentState();
    text(&font_ui_32,
         state == State::Pending     ? "Sending…"
         : state == State::Failed    ? "Not delivered"
         : state == State::Delivered ? "Delivered"
                                     : "Sent",
         kMargin, y);
    const std::string name = peer_.name;
    paragraph(state == State::Pending     ? "This can take a few seconds."
              : state == State::Failed    ? peer_.channel
                                                ? "The radio could not send it."
                                                : name + " did not confirm. Try again from a higher or more open place."
              : state == State::Delivered ? name + " received it."
              : peer_.channel             ? "A channel gives no confirmation that someone received it."
                                          : "Waiting for " + name + " to confirm.",
              y + 48);
    if (state == State::Failed) button("Try again", on<&Gps::retry>, last - 92, true);
    button("Done", on<&Gps::open<View::Position>>, last);
  }

  void send() {
    const messaging::Result result = messaging::send(peer_.id, text_.c_str());
    notice_ = messaging::describe(result);
    stale_ = true;
    if (result != messaging::Result::Ok) return;
    const std::vector<Message> all = messaging::messages(peer_.id);
    if (all.empty()) return;
    sent_ = all.back().id;
    sentState_ = all.back().state;
    sentRevision_ = messaging::revision();
  }
  void retry() {
    const messaging::Result result = messaging::retry(sent_);
    if (result != messaging::Result::Ok) sent_ = 0;  // back to the confirmation, with the reason
    notice_ = messaging::describe(result);
    stale_ = true;
  }

  struct Spot {
    lv_coord_t x, y;
    bool gap;
    bool operator==(const Spot &o) const { return x == o.x && y == o.y && gap == o.gap; }
  };

  View view_ = View::Position;
  gps::Status status_;
  std::string drawn_, notice_;
  bool stale_ = false;  // page to rebuild
  uint32_t checkedAt_ = 0, drawnAt_ = 0;
  std::unique_ptr<Hike> hike_;  // kept with its map while the app is open

  // Labels of the current page.
  lv_obj_t *title_ = nullptr, *detail_ = nullptr, *dot_ = nullptr, *note_ = nullptr;
  Field distance_, duration_, ascent_, extra_, altitude_, speed_;
  lv_obj_t *latitude_ = nullptr, *longitude_ = nullptr, *accuracy_ = nullptr, *heading_ = nullptr, *back_ = nullptr;
  lv_obj_t *satellite_ = nullptr, *satelliteDate_ = nullptr, *device_ = nullptr, *deviceDate_ = nullptr,
           *gap_ = nullptr;
  lv_obj_t *map_ = nullptr, *legend_ = nullptr;

  gps::Fix shown_;  // position on screen
  bool filled_ = true;
  gps::Power shownPower_ = gps::Power::Off;
  time_t nextAt_ = 0, fixAt_ = 0;
  long gapS_ = 0;

  gps::Track shownTrack_;
  std::vector<Spot> trail_;
  float scale_ = 0;  // pixels per metre

  std::vector<Conversation> conversations_;
  int firstRow_ = 0;
  Conversation peer_ = {};
  std::string text_;
  uint32_t sent_ = 0;  // message sent from this page, 0 if none
  mutable uint32_t sentRevision_ = 0;
  mutable State sentState_ = State::Pending;
};

}  // namespace

const AppInfo gps = {"GPS", "\xEF\x9B\xAC", []() -> App * { return new Gps; }};

}  // namespace apps
