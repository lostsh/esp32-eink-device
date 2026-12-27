// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Plays a scenario in the real interface (core/, apps/, ui/) with fake
// hardware, saves the screens as PGM in sim/out and fails if a check fails.
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <new>

#include "core/app_manager.h"
#include "feeds/articles.h"
#include "feeds/parse.h"
#include "feeds/service.h"
#include "feeds_test.h"
#include "fixtures.h"
#include "gps_test.h"
#include "hal/display.h"
#include "hal/hal.h"
#include "hike/service.h"
#include "hike_test.h"
#include "map_test.h"
#include "power_sim.h"
#include "sim.h"
#include "sim_mem.h"
#include "storage_sim.h"

long liveBlocks = 0;
void *sim_malloc(size_t size) {
  void *p = malloc(size);
  liveBlocks += p != nullptr;
  return p;
}
void sim_free(void *ptr) {
  liveBlocks -= ptr != nullptr;
  free(ptr);
}
void *sim_realloc(void *ptr, size_t size) {
  if (!ptr) return sim_malloc(size);
  return realloc(ptr, size);
}
void *operator new(size_t size) {
  if (void *p = sim_malloc(size)) return p;
  throw std::bad_alloc();
}
void *operator new(size_t size, const std::nothrow_t &) noexcept { return sim_malloc(size); }  // std::stable_sort
void operator delete(void *ptr) noexcept { sim_free(ptr); }
void operator delete(void *ptr, size_t) noexcept { sim_free(ptr); }

static constexpr int kW = 540, kH = 960;
static uint8_t screen[kW * kH];
int refreshes = 0;
static int fullRequests = 0;
static bool touching = false;
bool homeFlag = false, sideFlag = false;
static lv_point_t touchAt;
static int light = 0;
static hal::BusTest bus;
static bool radioOn = true;

namespace hal {
void begin() {}
const Status &status() {
  static Status s;
  s.expander = s.display = s.rtc = s.gauge = s.charger = s.sd = true;
  s.radio = radioOn;
  s.touch = "GT911";
  s.sdSizeMb = 30436;
  return s;
}
bool mountSd() { return true; }
Battery battery() { return {true, 82, 4015, 512}; }
RadioStats radioStats() { return {37, 1, -96.5f, 7.f}; }
bool radioWanted() { return radioOn; }
void setRadio(bool on) { radioOn = on; }
bool startBusTest() {
  bus = {BusTest::Running};
  return true;
}
BusTest busTest() { return bus; }
int backlight() { return light; }
void setBacklight(int level) { light = level; }
void requestQualityRefresh() { display::requestQuality(); }
void requestCleanRefresh() { fullRequests++; }
bool homePressed() {
  bool h = homeFlag;
  homeFlag = false;
  return h;
}
bool sidePressed() {
  bool h = sideFlag;
  sideFlag = false;
  return h;
}
void pauseBacklight(bool paused) { powerSim.lightPaused = paused; }
uint32_t freeHeap() { return 214 * 1024; }
uint32_t freePsram() { return 6900 * 1024; }
}  // namespace hal

namespace feeds {
static Snapshot current;
static uint32_t rev = 0;
static int syncs = 0;
static bool due = true;
void begin() {}
void sync() {
  if (current.state == SyncState::Running) return;
  current.state = SyncState::Running;
  syncs++;
  due = false;
  rev++;
}
bool syncDue() { return due; }
uint32_t revision() { return rev; }
Snapshot snapshot() { return current; }

static void finish(const char *error) {
  if (!*error) {
    Dashboard &d = current.data;
    TextSource place(fixture("place.json")), day(fixture("weather.json")), alerts(fixture("certfr.xml")),
        exploited(fixture("exploited.json")), lobsters(fixture("lobsters.xml")), linuxfr(fixture("linuxfr.atom"));
    parsePlace(place, d.weather);
    parseWeather(day, d.weather);
    const Section alertsBefore = d.alerts;
    const auto keep = [](Item &item, const std::string &html) { keepText(item, Section(), html); };
    parseCertFr(alerts, d.alerts);
    parseExploited(exploited, d.exploited, keep);
    parseLobsters(lobsters, d.lobsters);
    parseLinuxFr(linuxfr, d.linuxfr, keep);
    keepAlerts(d.alerts, alertsBefore, [](const Item &alert, std::string &html) {
      TextSource in(fixture("certfr-alert.json"));
      return alert.url.find("ALE-025") != std::string::npos && parseAlert(in, alert, html);
    });
    removeOldTexts(d);
    d.syncedAt = "25 Dec, 14:05";
  }
  current.state = *error ? SyncState::Failed : SyncState::Idle;
  current.message = error;
  rev++;
}
}  // namespace feeds

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px) {
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++) screen[y * kW + x] = lv_color_brightness(*px++) & 0xF0;  // 16 grays
  if (lv_disp_flush_is_last(drv)) refreshes++;
  lv_disp_flush_ready(drv);
}

void run(int ms) {
  for (int t = 0; t < ms; t += 5) {
    lv_tick_inc(5);
    app_manager::update();
    hike::update(lv_tick_get());
  }
}
void touch(bool down, int x, int y) {
  touchAt = {static_cast<lv_coord_t>(x), static_cast<lv_coord_t>(y)};
  touching = down;
}
void finishSync(const char *error) { feeds::finish(error); }
void tap(int x, int y, int holdMs, int waitMs) {
  touch(true, x, y);
  run(holdMs);
  touching = false;
  run(waitMs);
}
void drag(int x1, int y1, int x2, int y2) {
  touching = true;
  for (int i = 0; i <= 10; i++) {
    touchAt = {static_cast<lv_coord_t>(x1 + (x2 - x1) * i / 10), static_cast<lv_coord_t>(y1 + (y2 - y1) * i / 10)};
    run(25);
  }
  touching = false;
  run(200);
}
void save(const char *name) {
  char path[64];
  snprintf(path, sizeof path, "sim/out/%s.pgm", name);
  FILE *f = fopen(path, "wb");
  if (!f) {
    perror(path);
    exit(1);
  }
  fprintf(f, "P5 %d %d 255\n", kW, kH);
  fwrite(screen, 1, sizeof screen, f);
  fclose(f);
}

static bool findText(lv_obj_t *o, const char *text) {
  if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), text)) return true;
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++)
    if (findText(lv_obj_get_child(o, i), text)) return true;
  return false;
}
static int failures = 0;
void check(bool ok, const char *what) {
  printf("%s  %s\n", ok ? "ok   " : "FAILED", what);
  failures += !ok;
}
bool shows(const char *text) { return findText(lv_scr_act(), text); }

// The same screen, except the title bar, which has a clock.
static std::string picture() { return std::string(screen + 84 * kW, screen + sizeof screen); }

static void testArticleView() {
  // Buttons of an article, then arrows of a text and of a list.
  const auto back = [] { tap(140, 914); };
  const auto code = [] { tap(400, 914); };
  const auto textDown = [] { tap(494, 818); };
  const auto textUp = [] { tap(494, 134); };
  const auto listDown = [] { tap(494, 762); };
  const auto listUp = [] { tap(494, 136); };

  std::string list = picture();
  int before = refreshes;
  tap(270, 180);
  check(shows("QR code") && !shows("Scan to read") && refreshes == before + 1,
        "tapping a title opens the text of the article in one refresh");
  save("7-article");
  const std::string first = picture();
  before = refreshes;
  textDown();
  check(picture() != first && refreshes == before + 1, "article: next page in one refresh");
  save("7-article-2");
  const std::string second = picture();
  before = refreshes;
  code();
  check(shows("Scan to read") && shows("CERT-FR") && refreshes == before + 1, "article: QR code in one refresh");
  save("7-qrcode");
  code();
  check(picture() == second, "article: back to the same page of the text");
  before = refreshes;
  textUp();
  check(picture() == first && refreshes == before + 1, "article: previous page");
  textDown();
  textDown();
  textUp();
  const bool one = picture() == second;
  textUp();
  check(one && picture() == first, "article: two pages back");
  before = refreshes;
  textUp();
  check(refreshes == before, "article: nothing before the first page");
  for (int i = 0; i < 10; i++) textDown();
  save("7-article-end");
  before = refreshes;
  textDown();
  check(refreshes == before, "article: nothing after the last page");
  before = refreshes;
  back();
  check(picture() == list && refreshes == before + 1, "article: back to the list in one refresh");

  tap(270, 290);
  check(shows("not on the SD card yet") && shows("Scan to read") && !shows("Text"), "alert without its text: QR code");
  save("7-no-text");
  back();

  before = refreshes;
  listDown();
  check(shows("Exploited vulnerabilities") && shows("CVE-2026-125615") && refreshes == before + 1,
        "Cyber tab: second page in one refresh");
  save("6-cyber-2");
  list = picture();
  for (int y = 150; y < 700; y += 40) {
    tap(200, y);
    if (shows("QR code")) break;
  }
  save("7-exploited");
  // An update arrives while reading: the article stays, and so does the place in the list.
  before = refreshes;
  const std::string reading = picture();
  feeds::sync();
  run(100);
  feeds::finish("");
  run(200);
  check(shows("QR code") && refreshes == before && picture() == reading, "update received while reading: no refresh");
  before = refreshes;
  back();
  check(picture() == list && refreshes == before + 1, "article: back to the second page of the list in one refresh");
  listUp();
  check(shows("CERT-FR alerts"), "Cyber tab: back to the first page");

  tap(450, 920);
  check(shows("Lobsters") && shows("security"), "Tech tab");
  save("8-tech");
  tap(270, 180);
  check(shows("only gives a link") && shows("example.org") && shows("lobste.rs/s/000001") && shows("Scan to read"),
        "Lobsters: says that the text is elsewhere");
  save("8-lobsters");
  back();
  listDown();
  check(shows("LinuxFr.org"), "Tech tab: second page");
  save("8-tech-2");
  for (int y = 150; y < 740 && !shows("QR code"); y += 40) {
    tap(200, y);
    if (shows("only gives")) back();
  }
  check(shows("QR code"), "LinuxFr: text of the article");
  save("8-linuxfr");
  textDown();
  save("8-linuxfr-2");
  textDown();
  save("8-linuxfr-3");
  back();
  // Card removed.
  storage::sim::failing = true;
  tap(450, 920);
  tap(90, 920);
  tap(270, 560);
  check(shows("cannot be read") && shows("Scan to read"), "card removed: says it and shows the QR code");
  save("7-no-card");
  storage::sim::failing = false;
  homeFlag = true;
  run(200);
  check(shows("Reader"), "back to the home screen from an article");
}

int main() {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  mkdir("sim/out", 0755);
  if (!getenv("MONKEY")) {
    testFeeds(check);
    testGpsEngine();
    testHikeLogic();
    testMap();
  }
  lv_init();
  static lv_color_t buf[kW * 120];
  static lv_disp_draw_buf_t db;
  static lv_disp_drv_t dd;
  lv_disp_draw_buf_init(&db, buf, nullptr, kW * 120);
  lv_disp_drv_init(&dd);
  dd.hor_res = kW;
  dd.ver_res = kH;
  dd.draw_buf = &db;
  dd.flush_cb = flush;
  lv_disp_drv_register(&dd);
  static lv_indev_drv_t id;
  lv_indev_drv_init(&id);
  id.type = LV_INDEV_TYPE_POINTER;
  id.read_cb = [](lv_indev_drv_t *, lv_indev_data_t *d) {
    d->state = touching && !powerSim.touchAsleep ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    d->point = touchAt;
  };
  lv_indev_drv_register(&id);

  app_manager::begin();
  run(200);
  if (getenv("MONKEY")) return testStability(), failures ? 1 : 0;  // only the random use, see test_stability.cpp
  save("1-home");
  check(shows("Reader") && shows("Dashboard"), "the launcher shows its tiles");
  check(refreshes == 1, "a single refresh on opening");

  int before = refreshes;
  run(30000);
  check(refreshes == before, "no refresh at rest");

  tap(270, 878);
  save("2-settings");
  check(shows("SD card"), "the Settings tile opens");
  before = refreshes;
  tap(140, 634);
  check(light == 1 && shows("low"), "the light button changes the level");
  check(refreshes == before + 1, "one press = a single refresh");
  tap(270, 534);
  check(shows("running"), "the SPI test starts");
  bus = {hal::BusTest::Passed, 0, 1840, 0, 1312};
  run(100);
  check(shows("OK, 1840"), "the SPI test result is shown");
  save("3-spi-test");
  before = fullRequests;
  tap(400, 722);
  check(fullRequests == before + 1, "\"Clean screen\" requests a full refresh");

  tap(40, 40);
  check(shows("Reader"), "the back button returns to the home screen");

  // --- Dashboard ---
  tap(140, 700);
  check(feeds::syncs == 1 && shows("Updating") && shows("config.json"),
        "the dashboard opens, syncs and explains the configuration");
  feeds::finish("Cannot connect to Wi-Fi");
  run(100);
  check(shows("connect to Wi-Fi"), "a sync failure is shown");
  save("4-dashboard-empty");
  before = refreshes;
  tap(500, 845);
  check(feeds::syncs == 2 && refreshes == before + 1, "the button starts the sync again");
  before = refreshes;
  feeds::finish("");
  run(200);
  check(refreshes == before + 1 && shows("Papercut") && shows("25 Dec, 14:05"),
        "a single refresh when the data arrives");
  save("5-today");
  before = refreshes;
  run(60000);
  check(refreshes == before, "dashboard: no refresh at rest");
  feeds::due = true;
  run(100);
  check(feeds::syncs == 3 && shows("Updating"), "dashboard left open: automatic resync");
  feeds::finish("");
  run(200);
  tap(270, 920);
  check(shows("CERT-FR alerts") && shows("Papercut"), "Cyber tab");
  save("6-cyber");
  testArticleView();
  auto cycle = [] {
    tap(140, 700);
    tap(270, 920);
    tap(270, 180);
    tap(494, 818);
    tap(400, 914);
    tap(140, 914);
    tap(494, 762);
    tap(270, 180);
    homeFlag = true;
    run(100);
    tap(270, 878);
    homeFlag = true;
    run(100);
  };
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 50; i++) cycle();
  check(shows("Reader"), "the home button returns to the home screen");
  check(liveBlocks == blocks, "no memory block lost after 50 openings/closings");
  testReader();
  testMesh();
  testPower();
  testSleep();
  testGps();
  testGpsBoard();
  testHike();
  testStability();
  return failures ? 1 : 0;
}
