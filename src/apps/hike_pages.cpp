// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <math.h>
#include <string.h>
#include <strings.h>

#include <algorithm>

#include "gps/geo.h"
#include "hal/hal.h"
#include "hal/storage.h"
#include "hike.h"
#include "ui/scroll.h"
#include "ui/ui.h"

namespace apps {

namespace {

constexpr int kLine = 100, kHutLine = 156, kWaterLine = 128;
constexpr size_t kMaxPlaces = 40;

// "lake.gpx" gives "lake"; empty if the file is of another kind, or hidden (macOS leaves some).
std::string stem(const std::string &name, const char *extension) {
  const size_t end = strlen(extension);
  if (name.size() <= end || name[0] == '.' || strcasecmp(name.c_str() + name.size() - end, extension) != 0) return "";
  return name.substr(0, name.size() - end);
}

std::string baseName(const std::string &path, const char *extension) {
  return stem(path.substr(path.rfind('/') + 1), extension);
}

// "2026-12-25_1405" gives "25 Dec 2026 at 14:05"; anything else stays.
std::string recordedAt(const std::string &name) {
  tm t = {};
  int used = 0;
  if (sscanf(name.c_str(), "%4d-%2d-%2d_%2d%2d%n", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &used) !=
          5 ||
      t.tm_mon < 1 || t.tm_mon > 12)
    return name;
  t.tm_year -= 1900;
  t.tm_mon--;
  char text[32];
  strftime(text, sizeof text, "%d %b %Y at %H:%M", &t);
  return text + name.substr(used);
}

std::string size(uint32_t bytes) {
  return bytes < 1000000 ? format("%u KB", static_cast<unsigned>(bytes / 1000 + 1))
                         : format("%u MB", static_cast<unsigned>(bytes / 1000000));
}

std::string before(int minutes) {
  if (!minutes) return "at sunset";
  return minutes % 60 ? format("%d min before sunset", minutes) : format("%d h before sunset", minutes / 60);
}

const char *kindName(map::Kind kind) {
  return kind == map::Kind::Hut       ? "Hut"
         : kind == map::Kind::Shelter ? "Shelter"
         : kind == map::Kind::Water   ? "Water"
                                      : "Place";
}

}  // namespace

// --- Menu ---

void Hike::buildMenu() {
  head("Hike", on<&Hike::open<Screen::Map>>);
  int y = kHeadHeight;
  const auto entry = [&](const char *title, const std::string &detail, lv_event_cb_t action) {
    lv_obj_t *row = ui::box(root_);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_size(row, 540, kLine);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(row, action, LV_EVENT_CLICKED, this);
    line(&font_ui_32, title, kMargin, y + 10, kInner);
    line(&font_ui_24, detail, kMargin, y + 55, kInner);
    rule(y + kLine - 1);
    y += kLine;
  };
  const bool following = guide_.route != hike::State::None;
  const std::string map = baseName(hike::mapFile(), ".mbtiles");
  entry("Route",
        !following            ? "none"
        : guide_.name.empty() ? baseName(guide_.file, ".gpx")
                              : guide_.name,
        on<&Hike::open<Screen::Routes>>);
  if (following) {
    entry("Reverse the route", guide_.reversed ? "now from its end to its start" : "now from its start to its end",
          on<&Hike::reverse>);
    entry("Stop following the route", "its file stays on the SD card", on<&Hike::stopFollowing>);
  }
  entry("Map", map.empty() ? "none" : map, on<&Hike::open<Screen::Maps>>);
  entry("Nearby huts", "guarded or not, and shelters", on<&Hike::open<Screen::Huts>>);
  entry("Nearby water", "drinking water and springs", on<&Hike::open<Screen::Water>>);
  entry("Be back at the start", before(hike::marginMin()) + " (touch to change)", on<&Hike::nextMargin>);
  if (following || !map_ || map_->info().attribution.empty()) return;  // no room left with a route
  std::string sources = "Map: " + map_->info().attribution;
  for (size_t at = 0; (at = sources.find(", ", at)) != std::string::npos;) sources.replace(at, 2, "\n");
  lv_obj_t *l = text(&font_ui_22, sources, kMargin, y + 12, kInner);
  lv_obj_set_style_text_color(l, lv_color_hex(0x444444), 0);
}

void Hike::reverse() {
  hike::reverse();
  go(Screen::Map);
}

void Hike::stopFollowing() {
  hike::stopFollowing();
  go(Screen::Map);
}

void Hike::nextMargin() {
  size_t i = 0;
  while (i < std::size(hike::kMargins) && hike::kMargins[i] != hike::marginMin()) i++;
  hike::setMargin(hike::kMargins[(i + 1) % std::size(hike::kMargins)]);
  stale_ = true;
}

// --- Lists ---

void Hike::loadMaps() {
  empty_ =
      "No map yet.\n\nPrepare one on a computer with tools/make_map.py, then copy the mbtiles file into the "
      "/maps folder of the SD card.";
  std::vector<storage::Entry> files;
  storage::list("/maps", files);
  for (const storage::Entry &f : files) {
    const std::string name = stem(f.name, ".mbtiles"), path = "/maps/" + f.name;
    if (f.directory || name.empty()) continue;
    items_.push_back({name, size(f.size) + (path == hike::mapFile() ? ", in use" : ""), "", path});
  }
}

void Hike::loadRoutes() {
  empty_ =
      "No route yet.\n\nCopy .gpx files into the /routes folder of the SD card. The tracks you record will be "
      "listed here too.";
  std::vector<storage::Entry> files;
  storage::list("/routes", files);
  for (const storage::Entry &f : files) {
    const std::string name = stem(f.name, ".gpx"), path = "/routes/" + f.name;
    if (f.directory || name.empty()) continue;
    items_.push_back({name, path == guide_.file ? "route, followed now" : "route", "", path});
  }
  storage::list("/tracks", files);
  std::reverse(files.begin(), files.end());  // the latest first
  for (const storage::Entry &f : files) {
    const std::string name = stem(f.name, ".gpx"), path = "/tracks/" + f.name;
    if (f.directory || name.empty() || (recording() && path == status_.track.file)) continue;
    items_.push_back(
        {recordedAt(name), path == guide_.file ? "recorded track, followed now" : "recorded track", "", path});
  }
}

void Hike::loadPlaces() {
  const bool water = screen_ == Screen::Water;
  empty_ = mapFile_.empty() || mapError_ ? "Choose a map first: this list comes with it."
           : water ? "This map has no water points.\n\nPrepare it again with tools/make_map.py to add them."
                   : "This map has no huts.\n\nPrepare it again with tools/make_map.py to add them.";
  double latitude, longitude;
  if (!here(&latitude, &longitude)) view_->centre(&latitude, &longitude);
  for (map::Place &p : map_->places(latitude, longitude, kMaxPlaces, water)) {
    float east, north;
    geo::offset(latitude, longitude, p.latitude, p.longitude, east, north);
    std::string detail = roughly(hypotf(east, north)).text() + " " + cardinal(atan2f(east, north) * 180 / M_PI);
    if (p.altitudeM) detail += format(", at %d m", p.altitudeM);
    if (p.name.empty()) p.name = kindName(p.kind);
    items_.push_back({p.name, detail, p.note == p.name ? "" : !p.note.empty() ? p.note : kindName(p.kind), ""});
    places_.push_back(std::move(p));
  }
}

int Hike::lineHeight() const { return places_.empty() ? kLine : screen_ == Screen::Water ? kWaterLine : kHutLine; }

int Hike::perPage() const { return (lv_obj_get_height(root_) - kHeadHeight) / lineHeight(); }

void Hike::buildList() {
  if (!listed_) {
    listed_ = true;
    items_.clear();
    places_.clear();
    hal::mountSd();
    std::vector<storage::Entry> files;
    const bool card = storage::list("/", files);
    if (!card)
      empty_ = "The SD card cannot be read.\n\nCheck that it is in place, then open this page again.";
    else if (screen_ == Screen::Maps)
      loadMaps();
    else if (screen_ == Screen::Routes)
      loadRoutes();
    else
      loadPlaces();
  }
  double unused;
  head(screen_ == Screen::Maps     ? "Choose a map"
       : screen_ == Screen::Routes ? "Choose a route"
       : screen_ == Screen::Water  ? here(&unused, &unused) ? "Nearby water" : "Water around the map"
       : here(&unused, &unused)    ? "Nearby huts"
                                   : "Huts around the map",
       direct_ ? on<&Hike::open<Screen::Map>> : on<&Hike::open<Screen::Menu>>);
  if (items_.empty()) return void(paragraph(empty_, kHeadHeight + 12));

  const int height = lineHeight();
  const size_t shown = perPage(), total = items_.size();
  const bool longer = total > shown;
  const int width = 540 - (longer ? ui::kScrollWidth + 2 * 16 : 0), inner = width - kMargin - (longer ? 0 : kMargin);
  int y = kHeadHeight;
  for (size_t i = firstItem_; i < total && i < firstItem_ + shown; i++, y += height) {
    const Item &item = items_[i];
    lv_obj_t *row = ui::box(root_);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_size(row, width, height);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(row, reinterpret_cast<void *>(i));
    lv_obj_add_event_cb(
        row,
        [](lv_event_t *e) {
          static_cast<Hike *>(lv_event_get_user_data(e))
              ->choose(reinterpret_cast<size_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
        },
        LV_EVENT_CLICKED, this);
    lv_point_t size;
    lv_txt_get_size(&size, item.title.c_str(), &font_ui_32, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const bool wide = size.x > inner;
    line(wide ? &font_ui_24 : &font_ui_32, item.title, kMargin, y + (wide ? 17 : 10), inner);
    line(&font_ui_24, item.detail, kMargin, y + 54, inner);
    if (!item.note.empty())  // two lines: the phone number of the hut comes last
      lv_obj_set_height(line(&font_ui_22, item.note, kMargin, y + 88, inner), height - 98);
    rule(y + height - 1, 1, inner);
  }
  ui::scroll(root_, 540 - 16 - ui::kScrollWidth, kHeadHeight, lv_obj_get_height(root_) - kHeadHeight - 16, firstItem_,
             shown, total, on<&Hike::previousItems>, on<&Hike::nextItems>, this);
}

void Hike::previousItems() {
  firstItem_ -= std::min<size_t>(firstItem_, perPage());
  stale_ = true;
}

void Hike::nextItems() {
  firstItem_ += perPage();
  stale_ = true;
}

void Hike::choose(size_t index) {
  if (stale_ || index >= items_.size()) return;
  if (screen_ == Screen::Maps) {
    hike::setMap(items_[index].file);
  } else if (screen_ == Screen::Routes) {
    hike::follow(items_[index].file);
    overview_ = true;
    routeKey_.clear();  // even if it is the same one
    chosenAt_ = lv_tick_get();
  } else {
    focus_.reset(new map::Place(places_[index]));
    framed_ = false;
  }
  go(Screen::Map);
}

}  // namespace apps
