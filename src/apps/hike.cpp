// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hike.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include "gps/geo.h"
#include "hal/hal.h"
#include "hike/sun.h"
#include "ui/ui.h"

namespace apps {

namespace {

constexpr int kWidth = 540, kLegend = 34, kRow = 86;
constexpr int kTool = 76, kToolGap = 12;
constexpr int kColumns[] = {kMargin, 204, 376};

// While walking, the map only follows moves that show, at the pace of someone who looks or not.
constexpr int kMovedPx = 12, kEdgePx = 90;
constexpr uint32_t kMapLookedMs = 20000;
constexpr uint32_t kPatienceMs = 3000;  // a slow card: better a page without its map than nothing
constexpr uint32_t kReadingMs = 1500;
constexpr uint32_t kLostS = 60;  // a short loss under the trees is not worth a refresh

constexpr int kPanEdge = 130;    // touching the map this close to a side moves it that way
constexpr int kSwipePx = 40;     // from here, the finger moved the map
constexpr int kPanPercent = 60;  // of the picture
constexpr int kNearRouteM = 2000;

constexpr char kNothing[] = "–";

enum Kind {
  None,
  NotSaving,
  Missing,
  OffRoute,
  Late,
  NotResumed,
  RouteFailed,
  MapFailed,
  GpsOff,
  Loading,
  Searching,
  Lost,
  Backwards,
  Arrived,
  ToRoute,
  NoMap
};

// What the map showed last: found again when the app is reopened without a position.
struct {
  double latitude = 0, longitude = 0;
  int zoom = 0;  // 0: nothing yet
} last;
constexpr int kFirstZoom = 15;

// Without a map, the route and the position on white.
class Blank : public map::Map {
 public:
  Blank() {
    info_.minZoom = 9;
    info_.maxZoom = 17;
  }
  const map::Info &info() const override { return info_; }
  bool tile(int, int, int, uint8_t *) override { return false; }
  std::vector<map::Place> places(double, double, size_t, bool) override { return {}; }

 private:
  map::Info info_;
};

void triangle(lv_draw_ctx_t *context, const map::Point &a, const map::Point &b, const map::Point &c) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.bg_color = lv_color_black();
  const lv_point_t points[] = {{static_cast<lv_coord_t>(a.x), static_cast<lv_coord_t>(a.y)},
                               {static_cast<lv_coord_t>(b.x), static_cast<lv_coord_t>(b.y)},
                               {static_cast<lv_coord_t>(c.x), static_cast<lv_coord_t>(c.y)}};
  lv_draw_polygon(context, &dsc, points, 3);
}

// Head of an arrow around (x, y), towards (dx, dy), a unit vector. White edge: it stays readable over the map.
void arrowHead(lv_draw_ctx_t *context, int x, int y, float dx, float dy, float size, int edge) {
  const auto at = [&](float along, float aside) {
    return map::Point{x + static_cast<int>(lroundf((dx * along - dy * aside) * size)),
                      y + static_cast<int>(lroundf((dy * along + dx * aside) * size))};
  };
  const map::Point tip = at(1, 0), left = at(-0.8f, -0.75f), tail = at(-0.4f, 0), right = at(-0.8f, 0.75f);
  const map::Point outline[] = {tip, left, tail, right, tip};
  for (int i = 0; i < 4; i++)
    stroke(context, outline[i].x, outline[i].y, outline[i + 1].x, outline[i + 1].y, edge, lv_color_white());
  triangle(context, tip, left, tail);
  triangle(context, tip, tail, right);
}

void disc(lv_draw_ctx_t *context, int x, int y, int radius, lv_color_t color) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  dsc.bg_color = color;
  const lv_area_t area = {static_cast<lv_coord_t>(x - radius), static_cast<lv_coord_t>(y - radius),
                          static_cast<lv_coord_t>(x + radius), static_cast<lv_coord_t>(y + radius)};
  lv_draw_rect(context, &dsc, &area);
}

map::Point middle(const lv_obj_t *o) { return {(o->coords.x1 + o->coords.x2) / 2, (o->coords.y1 + o->coords.y2) / 2}; }

// "+" or "-", in the color of the border: the characters of the fonts are too small here.
void sign(lv_event_t *e, bool plus) {
  lv_obj_t *b = lv_event_get_target(e);
  const map::Point p = middle(b);
  const lv_color_t color = lv_obj_get_style_border_color(b, 0);
  stroke(lv_event_get_draw_ctx(e), p.x - 18, p.y, p.x + 18, p.y, 6, color);
  if (plus) stroke(lv_event_get_draw_ctx(e), p.x, p.y - 18, p.x, p.y + 18, 6, color);
}

Quantity climb(uint32_t metres) { return {std::to_string((metres + 5) / 10 * 10), "m"}; }

std::string clock(time_t t, int stepMin) { return t ? local(t / (60 * stepMin) * (60 * stepMin), "%H:%M") : kNothing; }

// Under the map there is only room for its authors; the menu gives the whole text.
std::string authors(const std::string &attribution) {
  std::string all;
  for (size_t at = 0; at < attribution.size();) {
    const size_t end = std::min(attribution.size(), attribution.find(", ", at));
    std::string part = attribution.substr(at, end - at);
    at = end + 2;
    if (part.compare(0, 2, "©") != 0) continue;
    const size_t contributors = part.find(" contributors");
    if (contributors != std::string::npos) part.resize(contributors);
    all += (all.empty() ? "" : " ") + part;
  }
  return all.empty() ? attribution : all;
}

}  // namespace

void Hike::onInit(lv_obj_t *root) {
  root_ = root;
  hal::requestQualityRefresh();
  next_ = Tab::Hike;
  screen_ = Screen::Map;
  build();
}

bool Hike::busy() const { return stale_ || touched_ || (screen_ == Screen::Map && view_ && view_->busy()); }

void Hike::go(Screen screen) {
  if ((screen == Screen::Map) != (screen_ == Screen::Map)) hal::requestQualityRefresh();
  direct_ = screen_ == Screen::Map;
  screen_ = screen;
  listed_ = false;
  firstItem_ = 0;
  stale_ = true;
}

// Gestures only change the state: the page is rebuilt or the map drawn again here, once.
void Hike::onUpdate() {
  const bool force = released();
  if (screen_ == Screen::Map && !stale_ && !(view_ && view_->busy()) &&
      (force || lv_tick_elaps(checkedAt_) >= kCheckMs))
    check(force);
  // Most routes are read at once: they show in the same refresh as the page, with the distances if the GPS is on.
  if (stale_ && screen_ == Screen::Map && overview_ && lv_tick_elaps(chosenAt_) < kReadingMs) {
    const hike::Guide g = hike::guide();
    if (g.route == hike::State::Loading || (g.route == hike::State::Ready && !g.placed && status_.fix.valid)) return;
  }
  if (stale_) build();
  if (screen_ != Screen::Map || !view_->busy()) return;
  if (!view_->step()) return hold();
  hal::requestQualityRefresh();  // as fast, and removes the ghosts of the last picture
  show();
}

// Until the map of a new page is ready, the panel keeps the previous screen: one refresh instead of two.
void Hike::hold() {
  if (!waiting_) return;
  waiting_ = lv_tick_elaps(waitingAt_) < kPatienceMs;
  (waiting_ ? lv_timer_pause : lv_timer_resume)(lv_disp_get_default()->refr_timer);
}

void Hike::check(bool force) {
  checkedAt_ = lv_tick_get();
  status_ = gps::status();
  // The hike service is one step behind the GPS: a point just saved is shown with its distances.
  const bool saved = status_.power == gps::Power::Resting && power_ != gps::Power::Resting;
  power_ = status_.power;
  if (saved && !force) return;
  // Long hike with nobody looking: one refresh per point, once it is saved.
  if (!force && untouched_ >= kLeftAfterMs && status_.intervalMin && shownPower_ == gps::Power::Resting &&
      (status_.power == gps::Power::Starting || status_.power == gps::Power::On))
    return;
  guide_ = hike::guide();
  if (signature() != drawn_) {
    stale_ = true;
    return;
  }
  if (lv_tick_elaps(drawnAt_) < untouched_) force = false;  // the gesture has already brought everything up to date
  if (!force && lv_tick_elaps(drawnAt_) < (untouched_ < kLeftAfterMs ? kMapLookedMs : kLeftMs)) return;

  if (goThere()) return;
  fill();
  double latitude, longitude;
  if (here(&latitude, &longitude)) {
    const map::Point p = view_->toScreen(latitude, longitude);
    const auto inside = [&](const map::Point &at, int edge) {
      return at.x >= edge && at.y >= edge && at.x < view_->width() - edge && at.y < view_->height() - edge;
    };
    const bool moved = hypotf(p.x - marker_.x, p.y - marker_.y) >= (force ? kMovedPx / 3 : kMovedPx);
    if (moved && follow_ && !inside(p, kEdgePx)) return view_->show(latitude, longitude, view_->zoom());
    if (moved && (inside(p, 0) || inside(marker_, 0))) return show();
  }
  if (!force && !worthARefresh()) return pending_.clear();
  if (apply()) {
    drawnAt_ = lv_tick_get();
    shownPower_ = status_.power;
  }
}

void Hike::build() {
  stale_ = false;
  checkedAt_ = drawnAt_ = lv_tick_get();
  status_ = gps::status();
  shownPower_ = status_.power;
  guide_ = hike::guide();
  lv_obj_clean(root_);
  pending_.clear();
  picture_ = noticeTitle_ = noticeDetail_ = scale_ = scaleText_ = plus_ = minus_ = centre_ = tag_ = nullptr;
  noticeHeight_ = 0;
  first_ = second_ = third_ = done_ = turnBack_ = sunset_ = altitude_ = {};
  if (screen_ == Screen::Map) return buildMap();
  if (screen_ == Screen::Menu) return buildMenu();
  buildList();
}

// --- State ---

bool Hike::here(double *latitude, double *longitude) const {
  if (!status_.fix.valid && status_.fixAgeS == UINT32_MAX) return false;
  *latitude = status_.fix.latitude;
  *longitude = status_.fix.longitude;
  return true;
}

bool Hike::lost() const {
  return !status_.fix.valid && (status_.power == gps::Power::Resting || status_.fixAgeS >= kLostS);
}

Hike::Notice Hike::notice() const {
  const bool known = status_.fix.valid || status_.fixAgeS != UINT32_MAX;
  if (recording() && status_.track.error)
    return {NotSaving, "Nothing is being saved", status_.track.error, true, on<&Hike::toTrack>};
  if (status_.power == gps::Power::Missing)
    return {Missing, "The GPS does not answer", "Touch here to know more", true, on<&Hike::toPosition>};
  const std::string way = "The route is " + roughly(guide_.offM).text() + " to the " + cardinal(guide_.backDeg);
  const bool off = guide_.placed && guide_.off;
  if (off && guide_.joined && status_.power != gps::Power::Off) return {OffRoute, "Off route", way, true};
  time_t now;
  if (guide_.placed && !guide_.arrived && guide_.turnBack && deviceTime(&now) && now > guide_.turnBack &&
      (!guide_.arrival || guide_.arrival > guide_.sunset - hike::marginMin() * 60))
    return {Late, "Turn back now", "Late already: the sun sets at " + clock(guide_.sunset, 1), true};
  if (status_.track.notResumed())
    return {NotResumed, "The recording has stopped", status_.track.error, true, on<&Hike::toTrack>};
  if (guide_.route == hike::State::Failed)
    return {RouteFailed, "This route cannot be used", guide_.error ? guide_.error : "", true,
            on<&Hike::open<Screen::Routes>>};
  if (mapError_) return {MapFailed, "This map cannot be used", mapError_, true, on<&Hike::open<Screen::Maps>>};
  if (status_.power == gps::Power::Off)
    return {GpsOff, "Turn on the GPS", "It is off: the map does not follow you", false, on<&Hike::turnOn>};
  if (guide_.route == hike::State::Loading) return {Loading, "", "Reading the route…"};
  if (!known) return {Searching, "", "Searching for the position: go outside"};
  if (lost()) {
    time_t t;
    return {Lost, "",
            deviceTime(&t) ? "Last position at " + clock(t - status_.fixAgeS, 1)
                           : "Last position " + elapsed(status_.fixAgeS) + " ago"};
  }
  if (guide_.backwards)
    return {Backwards, "Walking backwards?", "Touch here to reverse the route", false, on<&Hike::reverse>};
  if (guide_.arrived) return {Arrived, "", "You have arrived"};
  if (off) return {ToRoute, "", way};
  if (mapFile_.empty()) return {NoMap, "No map", "Touch here to choose one", false, on<&Hike::open<Screen::Maps>>};
  return {};
}

// On a loop, not when going on leads home in time, nor at the end.
bool Hike::mayTurnBack() const { return guide_.turnBack && !(guide_.loop && guide_.arrived); }

// What decides which elements are on the page.
std::string Hike::signature() const {
  return format("%d %d %d %d %d %d %d %d ", notice().kind, static_cast<int>(guide_.route), guide_.placed, guide_.joined,
                mayTurnBack(), static_cast<int>(status_.track.state), status_.track.error != nullptr,
                guide_.hasAltitudes) +
         guide_.file + (guide_.reversed ? " reversed " : " ") + hike::mapFile();
}

// --- Page ---

void Hike::buildMap() {
  openMap();
  loadRoute();
  if (!framed_)
    frame();
  else
    goThere();

  picture_ = lv_img_create(root_);
  if (view_->valid())
    lv_img_set_src(picture_, &image_);
  else
    lv_obj_set_size(picture_, view_->width(), view_->height());
  lv_obj_set_pos(picture_, 0, 0);
  lv_obj_add_flag(picture_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      picture_, [](lv_event_t *e) { static_cast<Hike *>(lv_event_get_user_data(e))->draw(e); }, LV_EVENT_DRAW_MAIN_END,
      this);
  lv_obj_add_event_cb(
      picture_,
      [](lv_event_t *e) {
        lv_indev_get_point(lv_indev_get_act(), &static_cast<Hike *>(lv_event_get_user_data(e))->pressed_);
      },
      LV_EVENT_PRESSED, this);
  lv_obj_add_event_cb(picture_, on<&Hike::onMapTouched>, LV_EVENT_CLICKED, this);

  centre_ = tool(on<&Hike::centre>, 2, [](lv_event_t *e) {
    lv_draw_ctx_t *context = lv_event_get_draw_ctx(e);
    const map::Point p = middle(lv_event_get_target(e));
    for (int i = -1; i <= 1; i += 2) {
      stroke(context, p.x + 10 * i, p.y, p.x + 23 * i, p.y, 4);
      stroke(context, p.x, p.y + 10 * i, p.x, p.y + 23 * i, 4);
    }
    spot(context, p.x, p.y, false);
    disc(context, p.x, p.y, 3, lv_color_black());
  });
  plus_ = tool(on<&Hike::zoomIn>, 1, [](lv_event_t *e) { sign(e, true); });
  minus_ = tool(on<&Hike::zoomOut>, 0, [](lv_event_t *e) { sign(e, false); });
  lv_obj_t *menu =
      button("Menu…", on<&Hike::open<Screen::Menu>>, view_->height() - kTool - kToolGap, false, kToolGap, 150);
  lv_obj_set_style_bg_color(menu, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);

  if (focus_) {
    tag_ = ui::label(root_, &font_ui_24, focus_->name.c_str());
    lv_label_set_long_mode(tag_, LV_LABEL_LONG_DOT);
    lv_obj_set_style_bg_color(tag_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(tag_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tag_, 3, 0);
    lv_obj_set_style_radius(tag_, 8, 0);
    lv_obj_set_style_pad_hor(tag_, 10, 0);
    lv_obj_set_style_pad_ver(tag_, 5, 0);
    lv_point_t size;
    lv_txt_get_size(&size, focus_->name.c_str(), &font_ui_24, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_size(tag_, std::min<int>(size.x + 28, kWidth - 16), 46);
  }

  const Notice n = notice();
  if (n.kind) buildNotice(n);
  if (recording() && !status_.track.error) buildTag();

  // Below the map rather than over it.
  const int y = view_->height();
  scale_ = ui::box(root_);
  lv_obj_set_pos(scale_, kMargin, y + 10);
  lv_obj_set_height(scale_, 13);
  lv_obj_set_style_border_width(scale_, 3, 0);
  lv_obj_set_style_border_side(scale_, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT, 0);
  scaleText_ = text(&font_ui_22, "", 0, y + 3);
  if (!map_->info().attribution.empty()) {
    lv_obj_t *l = line(&font_ui_22, authors(map_->info().attribution), 210, y + 3, 540 - 210 - kMargin);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
  }

  buildPanel(y + kLegend);
  tabs(Tab::Hike, [](lv_event_t *e) { static_cast<Hike *>(lv_event_get_user_data(e))->next_ = tabOf(e); });
  drawn_ = signature();
  waiting_ = true;
  waitingAt_ = lv_tick_get();
  if (view_->busy())
    hold();
  else
    show();
}

lv_obj_t *Hike::tool(lv_event_cb_t action, int row, lv_event_cb_t icon) {
  lv_obj_t *b =
      button("", action, view_->height() - (row + 1) * (kTool + kToolGap), false, kWidth - kToolGap - kTool, kTool);
  lv_obj_set_style_bg_color(b, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_add_event_cb(b, icon, LV_EVENT_DRAW_MAIN_END, nullptr);
  return b;
}

void Hike::buildNotice(const Notice &n) {
  const lv_color_t ink = n.alarm ? lv_color_white() : lv_color_black();
  lv_obj_t *b = ui::box(root_);
  lv_point_t size;
  lv_txt_get_size(&size, n.detail.c_str(), &font_ui_24, 0, 0, kInner, LV_TEXT_FLAG_NONE);
  const int detail = std::min<int>(size.y, 3 * lv_font_get_line_height(&font_ui_24));
  noticeHeight_ = (n.title.empty() ? 17 : n.detail.empty() ? 64 : 61) + (n.detail.empty() ? 0 : detail);
  lv_obj_set_size(b, kWidth, noticeHeight_);
  lv_obj_set_style_bg_color(b, n.alarm ? lv_color_black() : lv_color_white(), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(b, 3, 0);
  lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
  if (n.action) {
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, n.action, LV_EVENT_CLICKED, this);
  }
  const auto part = [&](const lv_font_t *font, const std::string &content, int y, int height) {
    lv_obj_t *l = ui::label(b, font, content.c_str());
    lv_obj_set_style_text_color(l, ink, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, kInner, height);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
  };
  if (!n.title.empty()) noticeTitle_ = part(&font_ui_32, n.title, 5, lv_font_get_line_height(&font_ui_32));
  if (!n.detail.empty()) noticeDetail_ = part(&font_ui_24, n.detail, n.title.empty() ? 5 : 47, detail);
}

// The buttons are in the Track tab: here, only a reminder in a corner of the map.
void Hike::buildTag() {
  lv_obj_t *l =
      ui::label(root_, &font_ui_22, status_.track.state == gps::Recording::Paused ? "Recording paused" : "Recording");
  lv_obj_set_style_bg_color(l, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(l, 8, 0);
  lv_obj_set_style_pad_ver(l, 4, 0);
  lv_obj_set_pos(l, kToolGap, noticeHeight_ + kToolGap);
}

// Is there something to measure? Otherwise the map takes the place.
bool Hike::figures() const {
  return guide_.route == hike::State::Ready || guide_.route == hike::State::Loading || recording();
}

int Hike::mapHeight() const { return bodyHeight() - kLegend - 8 - kRow * (figures() ? 2 : 1); }

void Hike::buildPanel(int y) {
  const auto figure = [&](const char *name, int column, int row) {
    return field(name, kColumns[column], y + 8 + row * kRow, row || !figures() ? &font_ui_32 : &font_digits_48, 160);
  };
  if (guide_.route == hike::State::Ready || guide_.route == hike::State::Loading) {
    first_ = figure(guide_.placed ? "Distance left" : "Length", 0, 0);
    second_ = figure(guide_.placed ? "Ascent left" : "Ascent", 1, 0);
    third_ = figure("Arrival", 2, 0);
  } else if (recording()) {
    first_ = figure("Walked", 0, 0);
    second_ = figure("Ascent", 1, 0);
    third_ = figure("Duration", 2, 0);
  }
  const int row = figures() ? 1 : 0;
  int column = 0;
  if (mayTurnBack())
    turnBack_ = figure("Turn back by", column++, row);
  else if (guide_.placed && guide_.joined)
    done_ = figure("Done", column++, row);
  sunset_ = figure("Sunset", column++, row);
  altitude_ = figure("Altitude", column, row);
}

// Texts only.
void Hike::fill() {
  const Notice n = notice();
  put(noticeTitle_, n.title);
  put(noticeDetail_, n.detail);
  const Quantity none = {kNothing, ""};
  if (guide_.route == hike::State::Ready) {
    put(first_, roughly(guide_.placed ? guide_.leftM : guide_.totalM));
    put(second_, guide_.hasAltitudes ? climb(guide_.placed ? guide_.ascentLeftM : guide_.totalAscentM) : none);
    // The arrival moves on its own when standing still.
    put(third_, {clock(guide_.off ? 0 : guide_.arrival, 1), ""}, true);
  } else if (guide_.route == hike::State::Loading) {
    for (const Field *f : {&first_, &second_, &third_}) put(*f, none);
  } else {
    const gps::Track &t = status_.track;
    put(first_, roughly(t.distanceM));
    put(second_, {std::to_string(t.ascentM), "m"});
    put(third_,
        {format("%u:%02u", static_cast<unsigned>(t.durationS / 3600), static_cast<unsigned>(t.durationS / 60 % 60)),
         ""},
        true);
  }
  put(turnBack_, {clock(guide_.turnBack, 5), ""}, true);
  put(done_, roughly(guide_.doneM));
  time_t sunset = guide_.sunset, now;
  double latitude, longitude;
  if (guide_.route != hike::State::Ready && deviceTime(&now) && here(&latitude, &longitude))
    sunset = hike::sunset(latitude, longitude, now);
  put(sunset_, {clock(sunset, 1), ""}, true);
  const bool high = status_.fix.hasAltitude && (status_.fix.valid || status_.fixAgeS != UINT32_MAX);
  put(altitude_, high ? Quantity{metres(status_.fix.altitudeM), "m"} : none, true);
}

// --- Map ---

void Hike::openMap() {
  const std::string file = hike::mapFile();
  if (view_ && file == mapFile_ && !mapError_) {
    if (view_->height() == mapHeight()) return;
    // The figures came or went: same place, another height.
    double latitude, longitude;
    const int zoom = view_->zoom();
    view_->centre(&latitude, &longitude);
    openView();
    return view_->show(latitude, longitude, zoom);
  }
  if (file != mapFile_) framed_ = false;
  view_.reset();
  map_.reset();
  mapError_ = nullptr;
  mapFile_ = file;
  if (!file.empty()) {
    map_ = map::open(file, &mapError_);
    if (!map_ && !mapError_) mapError_ = "Unknown error";
  }
  if (!map_) map_.reset(new Blank);
  framed_ = false;
  openView();
}

void Hike::openView() {
  view_.reset();  // before the new one: the memory
  view_.reset(new map::View(*map_, kWidth, mapHeight()));
  if (!view_->valid()) mapError_ = "Not enough memory for the map";
  image_ = {};
  image_.header.cf = LV_IMG_CF_TRUE_COLOR;
  image_.header.w = view_->width();
  image_.header.h = view_->height();
  image_.data_size = view_->width() * view_->height() * sizeof(uint16_t);
  image_.data = reinterpret_cast<const uint8_t *>(view_->pixels());
}

void Hike::loadRoute() {
  const std::string key = guide_.route == hike::State::Ready ? guide_.file + (guide_.reversed ? "<" : ">") : "";
  if (key == routeKey_) return;
  routeKey_ = key;
  route_.clear();
  if (key.empty()) return;
  const std::vector<hike::LinePoint> &line = hike::line();
  route_.reserve(line.size());
  for (const hike::LinePoint &p : line) route_.push_back({map::project(p.latitude, p.longitude, 0), p.gap});
  if (overview_) framed_ = false;
}

void Hike::loadTrail() {
  trail_.clear();
  double latitude, longitude;
  if (!recording() || !gps::trackStart(&latitude, &longitude)) return;
  for (const gps::Point &p : gps::shape(600)) {
    // Inverse of what the GPS engine did: metres on the ellipsoid, at the latitude halfway.
    const geo::Degree degree(latitude + p.northM / 222640);
    trail_.push_back({map::project(latitude + p.northM / degree.northM, longitude + p.eastM / degree.eastM, 0), p.gap});
  }
}

// Where to look at first, or after another map or another route.
void Hike::frame() {
  framed_ = true;
  double latitude, longitude;
  const map::Info &info = map_->info();
  const bool overview = overview_ && !route_.empty() && !nearRoute();
  if (!route_.empty()) overview_ = false;
  follow_ = !overview;  // as soon as the position is known
  distant_ = false;
  if (focus_) {
    follow_ = false;
    return view_->show(focus_->latitude, focus_->longitude, std::max(last.zoom, kFirstZoom));
  }
  if (follow_ && here(&latitude, &longitude))
    return view_->show(latitude, longitude, last.zoom ? last.zoom : kFirstZoom);
  const bool blank = mapFile_.empty() || mapError_;
  if (!overview && last.zoom &&
      (blank || (last.latitude > info.south && last.latitude < info.north && last.longitude > info.west &&
                 last.longitude < info.east)))
    return view_->show(last.latitude, last.longitude, last.zoom);
  distant_ = true;
  if (!route_.empty()) return fit();
  if (blank) return view_->show(46.6, 2.5, info.minZoom);  // nothing to show at all: France
  view_->show((info.south + info.north) / 2, (info.west + info.east) / 2, info.minZoom);
}

// The position has just been found.
bool Hike::goThere() {
  double latitude, longitude;
  if (!follow_ || marked_ || !here(&latitude, &longitude)) return false;
  view_->show(latitude, longitude, distant_ ? kFirstZoom : view_->zoom());
  distant_ = false;
  return true;
}

bool Hike::nearRoute() const {
  double latitude, longitude;
  if (!here(&latitude, &longitude)) return false;
  const map::Pixel p = map::project(latitude, longitude, 0);
  const double limit = kNearRouteM / map::metresPerPixel(latitude, 0);
  return std::any_of(route_.begin(), route_.end(),
                     [&](const WorldPoint &w) { return hypot(w.at.x - p.x, w.at.y - p.y) < limit; });
}

// The whole route, or its start if the map does not go that far.
void Hike::fit() {
  map::Pixel low = route_[0].at, high = low;
  for (const WorldPoint &p : route_) {
    low = {std::min(low.x, p.at.x), std::min(low.y, p.at.y)};
    high = {std::max(high.x, p.at.x), std::max(high.y, p.at.y)};
  }
  const auto fits = [&](int zoom) {
    return ldexp(high.x - low.x, zoom) < view_->width() - 80 && ldexp(high.y - low.y, zoom) < view_->height() - 150;
  };
  const map::Info &info = map_->info();
  int zoom = std::min(info.maxZoom, 16);
  while (zoom > info.minZoom && !fits(zoom)) zoom--;
  double latitude, longitude;
  const map::Pixel middle = {(low.x + high.x) / 2, (low.y + high.y) / 2};
  map::unproject(fits(zoom) ? middle : route_[0].at, 0, &latitude, &longitude);
  view_->show(latitude, longitude, zoom);
}

// The picture is ready, or something moved over it: everything is brought up to date, for a single refresh.
void Hike::show() {
  waiting_ = false;
  drawnAt_ = lv_tick_get();
  status_ = gps::status();
  shownPower_ = status_.power;
  fill();
  apply();

  loadTrail();
  arrows_.clear();
  trace(route_, routeOnScreen_, &arrows_);
  trace(trail_, trailOnScreen_, nullptr);
  double latitude, longitude;
  marked_ = here(&latitude, &longitude);
  if (marked_) marker_ = view_->toScreen(latitude, longitude);

  view_->centre(&last.latitude, &last.longitude);
  last.zoom = view_->zoom();
  const map::Info &info = map_->info();
  const auto enable = [](lv_obj_t *b, bool on) {
    lv_obj_set_style_border_color(b, on ? lv_color_black() : lv_color_hex(0x888888), 0);
  };
  enable(plus_, last.zoom < info.maxZoom);
  enable(minus_, last.zoom > info.minZoom);
  (follow_ || !marked_ ? lv_obj_add_flag : lv_obj_clear_flag)(centre_, LV_OBJ_FLAG_HIDDEN);

  const double metre = 1 / map::metresPerPixel(last.latitude, last.zoom);
  int length = 10;
  for (const int step : {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000})
    if (step * metre <= 110) length = step;
  const int width = lround(length * metre);
  lv_obj_set_width(scale_, width);
  lv_obj_set_x(scaleText_, kMargin + width + 10);
  ui::setText(scaleText_, format(length < 1000 ? "%d m" : "%d km", length < 1000 ? length : length / 1000).c_str());

  if (tag_) {
    const map::Point p = view_->toScreen(focus_->latitude, focus_->longitude);
    const int w = lv_obj_get_style_width(tag_, 0);
    lv_obj_set_pos(tag_, std::max(8, std::min(p.x - w / 2, kWidth - 8 - w)), p.y - 64);
    const bool inside = p.x > 0 && p.x < view_->width() && p.y > 64 && p.y < view_->height();
    (inside ? lv_obj_clear_flag : lv_obj_add_flag)(tag_, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_invalidate(picture_);
}

// The part of a line inside the picture: a route goes much further than the 16 bits of LVGL.
void Hike::trace(const std::vector<WorldPoint> &line, std::vector<Segment> &out, std::vector<Mark> *arrows) const {
  constexpr int kOver = 20, kShortest = 4, kBetweenArrows = 190, kArrowChord = 16;
  const float right = view_->width() + kOver, bottom = view_->height() + kOver;
  out.clear();
  map::Point a, chord;
  float walked = kBetweenArrows / 2;
  for (size_t i = 0; i < line.size(); i++) {
    const map::Point b = view_->toScreen(line[i].at);
    if (!i || line[i].gap) {
      a = chord = b;
      continue;
    }
    const float dx = b.x - a.x, dy = b.y - a.y, length = hypotf(dx, dy);
    if (length < kShortest && i + 1 < line.size() && !line[i + 1].gap) continue;
    // Liang-Barsky.
    float from = 0, to = 1;
    const auto clip = [&](float step, float room) {  // keeps the t where t * step <= room
      if (step == 0) return room >= 0;
      const float t = room / step;
      if (step > 0)
        to = std::min(to, t);
      else
        from = std::max(from, t);
      return from <= to;
    };
    const bool seen =
        clip(-dx, a.x + kOver) && clip(dx, right - a.x) && clip(-dy, a.y + kOver) && clip(dy, bottom - a.y);
    if (seen) {
      const auto at = [](float v) { return static_cast<lv_coord_t>(lroundf(v)); };
      out.push_back({at(a.x + from * dx), at(a.y + from * dy), at(a.x + to * dx), at(a.y + to * dy)});
      walked += (to - from) * length;
      const float x = b.x - chord.x, y = b.y - chord.y, span = hypotf(x, y);
      if (arrows && walked >= kBetweenArrows && span >= kArrowChord) {
        if (to == 1) arrows->push_back({(b.x + chord.x) / 2, (b.y + chord.y) / 2, x / span, y / span});
        walked = 0;
      }
      if (span >= kArrowChord) chord = b;
    } else {
      chord = b;
    }
    a = b;
  }
}

void Hike::draw(lv_event_t *e) const {
  lv_draw_ctx_t *context = lv_event_get_draw_ctx(e);
  const int x = picture_->coords.x1, y = picture_->coords.y1;
  const auto pass = [&](const std::vector<Segment> &line, int width, lv_color_t color) {
    for (const Segment &s : line) stroke(context, x + s.x1, y + s.y1, x + s.x2, y + s.y2, width, color);
  };
  // The route is a thick black line, hollow where it has been walked.
  pass(routeOnScreen_, 13, lv_color_white());
  pass(routeOnScreen_, 7, lv_color_black());
  pass(trailOnScreen_, 13, lv_color_white());
  pass(trailOnScreen_, 9, lv_color_black());
  pass(trailOnScreen_, 4, lv_color_white());
  for (const Mark &m : arrows_) arrowHead(context, x + m.x, y + m.y, m.dx, m.dy, 13, 5);

  const auto visible = [&](const map::Point &p) {
    return p.x > -40 && p.y > -40 && p.x < view_->width() + 40 && p.y < view_->height() + 40;
  };
  if (!route_.empty()) {
    const map::Point start = view_->toScreen(route_.front().at), end = view_->toScreen(route_.back().at);
    if (visible(end)) {
      disc(context, x + end.x, y + end.y, 16, lv_color_white());
      disc(context, x + end.x, y + end.y, 13, lv_color_black());
      disc(context, x + end.x, y + end.y, 9, lv_color_white());
      disc(context, x + end.x, y + end.y, 5, lv_color_black());
    }
    if (visible(start) && !guide_.loop) {
      disc(context, x + start.x, y + start.y, 13, lv_color_white());
      spot(context, x + start.x, y + start.y, false);
    }
  }
  // Touching the map near a side moves it.
  const int w = view_->width(), h = view_->height(), top = noticeHeight_;
  const struct {
    int x, y, dx, dy;
  } sides[] = {{10, (top + h) / 2, -1, 0},
               {w - 10, (top + h - 3 * (kTool + kToolGap)) / 2, 1, 0},
               {w / 2, top + 10, 0, -1},
               {w / 2, h - 10, 0, 1}};
  for (const auto &s : sides) {
    for (const int width : {10, 4}) {
      const lv_color_t color = width > 4 ? lv_color_white() : lv_color_black();
      for (const int side : {-1, 1})
        stroke(context, x + s.x, y + s.y, x + s.x - 9 * s.dx + 18 * side * s.dy, y + s.y - 9 * s.dy + 18 * side * s.dx,
               width, color);
    }
  }
  const bool nothing = mapFile_.empty() && route_.empty() && notice().kind != NoMap;
  if (nothing || (!mapFile_.empty() && !mapError_ && view_->empty())) {
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    const lv_coord_t left = x + 40, up = y + top + 40;
    const lv_area_t area = {left, up, static_cast<lv_coord_t>(left + 410), static_cast<lv_coord_t>(up + 70)};
    lv_draw_rect(context, &dsc, &area);
    write(context, nothing ? "No map: copy one to the SD card," : "This map does not cover this place,", left + 8,
          up + 5, 400);
    write(context, nothing ? "then choose it: Menu, Map." : "or the SD card is out: Menu, Map.", left + 8, up + 35,
          400);
  }
  if (focus_) {
    const map::Point p = view_->toScreen(focus_->latitude, focus_->longitude);
    if (visible(p)) arrowHead(context, x + p.x, y + p.y - 12, 0, 1, 12, 6);
  }
  if (!marked_ || !visible(marker_)) return;
  const gps::Fix &fix = status_.fix;
  const int mx = x + marker_.x, my = y + marker_.y;
  if (fix.valid && fix.hasCourse) {
    const float course = fix.courseDeg * static_cast<float>(M_PI) / 180;
    for (const int radius : {29, 26, 22})
      disc(context, mx, my, radius, radius == 26 ? lv_color_black() : lv_color_white());
    return arrowHead(context, mx, my, sinf(course), -cosf(course), 19, 1);
  }
  disc(context, mx, my, 19, lv_color_white());
  disc(context, mx, my, 15, lv_color_black());
  if (!fix.valid) disc(context, mx, my, 10, lv_color_white());
}

// --- Gestures ---

void Hike::onMapTouched() {
  lv_point_t p;
  lv_indev_get_point(lv_indev_get_act(), &p);
  int dx = pressed_.x - p.x, dy = pressed_.y - p.y;
  if (abs(dx) < kSwipePx && abs(dy) < kSwipePx) {
    const int px = p.x - picture_->coords.x1, py = p.y - picture_->coords.y1;
    dx = (px < kPanEdge ? -1 : px >= view_->width() - kPanEdge ? 1 : 0) * view_->width() * kPanPercent / 100;
    dy = (py < kPanEdge ? -1 : py >= view_->height() - kPanEdge ? 1 : 0) * view_->height() * kPanPercent / 100;
    if (!dx && !dy) return;
  }
  follow_ = false;
  view_->move(dx, dy);
}

void Hike::zoom(int step) {
  const int zoom = view_->zoom() + step;
  if (zoom < map_->info().minZoom || zoom > map_->info().maxZoom) return;
  distant_ = false;
  double latitude, longitude;
  if (follow_ && here(&latitude, &longitude))
    view_->show(latitude, longitude, zoom);
  else
    view_->zoom(zoom);
}

void Hike::centre() {
  double latitude, longitude;
  if (!here(&latitude, &longitude)) return;
  follow_ = true;
  if (focus_) {
    focus_.reset();
    stale_ = true;
  }
  view_->show(latitude, longitude, view_->zoom());
}

void Hike::turnOn() {
  gps::turnOn();
  stale_ = true;
}

}  // namespace apps
