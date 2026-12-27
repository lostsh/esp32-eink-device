// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// "Hike" tab of the GPS app: the map with the route and the position (hike.cpp), and the lists behind its menu
// (hike_pages.cpp). Gps shows it like an app inside its own area.
#include <memory>
#include <string>
#include <vector>

#include "gps/service.h"
#include "hike/service.h"
#include "map/map.h"
#include "map/view.h"
#include "page.h"

namespace apps {

class Hike : public Page {
 public:
  void onInit(lv_obj_t *root) override;  // again each time the tab is shown: the map stays in memory
  void onUpdate() override;
  bool busy() const override;
  Tab next() const { return next_; }  // the tab asked for

 private:
  enum class Screen { Map, Menu, Maps, Routes, Huts, Water };
  // What the walker must know, over the top of the map.
  struct Notice {
    int kind = 0;  // when it changes, the page is redrawn at once
    std::string title, detail;
    bool alarm = false;
    lv_event_cb_t action = nullptr;
  };
  struct WorldPoint {
    map::Pixel at;  // zoom 0
    bool gap;
  };
  struct Segment {
    lv_coord_t x1, y1, x2, y2;
  };
  struct Mark {
    int x, y;
    float dx, dy;
  };
  struct Item {
    std::string title, detail, note, file;
  };

  template <void (Hike::*Action)()>
  static void on(lv_event_t *e) {
    (static_cast<Hike *>(lv_event_get_user_data(e))->*Action)();
  }
  template <Screen Target>
  void open() {
    go(Target);
  }
  void go(Screen screen);
  void build();

  // --- Map (hike.cpp) ---
  bool here(double *latitude, double *longitude) const;  // the last known position
  bool lost() const;
  bool recording() const { return status_.track.state != gps::Recording::Idle; }
  Notice notice() const;
  std::string signature() const;
  void check(bool force);
  void hold();
  void buildMap();
  void buildPanel(int y);
  void buildNotice(const Notice &n);
  void buildTag();
  bool figures() const;
  int mapHeight() const;
  void openMap();
  void openView();
  void loadRoute();
  void loadTrail();
  void frame();
  bool goThere();
  bool nearRoute() const;
  bool mayTurnBack() const;
  void fit();
  void show();
  void fill();
  void trace(const std::vector<WorldPoint> &line, std::vector<Segment> &out, std::vector<Mark> *arrows) const;
  void draw(lv_event_t *e) const;
  lv_obj_t *tool(lv_event_cb_t action, int row, lv_event_cb_t icon);
  void onMapTouched();
  void zoomIn() { zoom(1); }
  void zoomOut() { zoom(-1); }
  void zoom(int step);
  void centre();
  void turnOn();
  void toTrack() { next_ = Tab::Track; }
  void toPosition() { next_ = Tab::Position; }

  // --- Lists (hike_pages.cpp) ---
  void buildMenu();
  void buildList();
  void loadMaps();
  void loadRoutes();
  void loadPlaces();
  void reverse();
  void stopFollowing();
  void nextMargin();
  void previousItems();
  void nextItems();
  void choose(size_t index);
  int lineHeight() const;
  int perPage() const;

  Screen screen_ = Screen::Map;
  bool direct_ = false;  // list opened from the map rather than from the menu: its arrow goes back there
  Tab next_ = Tab::Hike;
  gps::Status status_;
  hike::Guide guide_;
  gps::Power power_ = gps::Power::Off, shownPower_ = gps::Power::Off;  // read last, on screen
  std::string drawn_;
  bool stale_ = false;
  uint32_t checkedAt_ = 0, drawnAt_ = 0;

  // The map must outlive its view.
  std::string mapFile_;
  const char *mapError_ = nullptr;
  std::unique_ptr<map::Map> map_;
  std::unique_ptr<map::View> view_;
  lv_img_dsc_t image_ = {};
  bool distant_ = false;   // shown from afar for want of a position
  bool framed_ = false;    // the view was given a place to show
  bool follow_ = true;     // the position stays in the picture
  bool overview_ = false;  // a route was just chosen: show it whole
  bool waiting_ = false;   // nothing shown yet since the page was built
  uint32_t waitingAt_ = 0, chosenAt_ = 0;

  std::string routeKey_;
  std::vector<WorldPoint> route_, trail_;
  std::vector<Segment> routeOnScreen_, trailOnScreen_;
  std::vector<Mark> arrows_;
  map::Point marker_;
  bool marked_ = false;
  std::unique_ptr<map::Place> focus_;  // hut chosen in the list

  lv_obj_t *picture_ = nullptr, *noticeTitle_ = nullptr, *noticeDetail_ = nullptr, *scale_ = nullptr,
           *scaleText_ = nullptr, *plus_ = nullptr, *minus_ = nullptr, *centre_ = nullptr, *tag_ = nullptr;
  int noticeHeight_ = 0;
  Field first_, second_, third_, done_, turnBack_, sunset_, altitude_;
  lv_point_t pressed_ = {};

  std::vector<Item> items_;
  std::vector<map::Place> places_;
  std::string empty_;  // why the list has nothing
  size_t firstItem_ = 0;
  bool listed_ = false;
};

}  // namespace apps
