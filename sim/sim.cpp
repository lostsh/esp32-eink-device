// Déroule un scénario dans l'interface réelle (core/, apps/, ui/) avec un matériel
// factice, enregistre les écrans en PGM dans sim/out et échoue si un contrôle échoue.
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <new>

#include "core/app_manager.h"
#include "feeds/parse.h"
#include "feeds/service.h"
#include "feeds_test.h"
#include "fixtures.h"
#include "hal/hal.h"
#include "sim.h"
#include "sim_mem.h"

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
bool homeFlag = false;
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
Battery battery() { return {true, 82, 4015, 512}; }
RadioStats radioStats() { return {37, 1, -96.5f, 7.f}; }
bool radioWanted() { return radioOn; }
void setRadio(bool on) { radioOn = on; }
bool startBusTest() { bus = {BusTest::Running}; return true; }
BusTest busTest() { return bus; }
int backlight() { return light; }
void setBacklight(int level) { light = level; }
void requestQualityRefresh() {}
void requestCleanRefresh() { fullRequests++; }
bool homePressed() { bool h = homeFlag; homeFlag = false; return h; }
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
    parseCertFr(alerts, d.alerts);
    parseExploited(exploited, d.exploited);
    parseLobsters(lobsters, d.lobsters);
    parseLinuxFr(linuxfr, d.linuxfr);
    d.syncedAt = "25/12 à 14:05";
  }
  current.state = *error ? SyncState::Failed : SyncState::Idle;
  current.message = error;
  rev++;
}
}  // namespace feeds

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px) {
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++) screen[y * kW + x] = lv_color_brightness(*px++) & 0xF0;  // 16 gris
  if (lv_disp_flush_is_last(drv)) refreshes++;
  lv_disp_flush_ready(drv);
}

void run(int ms) {
  for (int t = 0; t < ms; t += 5) {
    lv_tick_inc(5);
    app_manager::update();
  }
}
void tap(int x, int y, int holdMs, int waitMs) {
  touchAt = {static_cast<lv_coord_t>(x), static_cast<lv_coord_t>(y)};
  touching = true;
  run(holdMs);
  touching = false;
  run(waitMs);
}
void save(const char *name) {
  char path[64];
  snprintf(path, sizeof path, "sim/out/%s.pgm", name);
  FILE *f = fopen(path, "wb");
  if (!f) { perror(path); exit(1); }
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
  printf("%s  %s\n", ok ? "ok   " : "ÉCHEC", what);
  failures += !ok;
}
bool shows(const char *text) { return findText(lv_scr_act(), text); }

int main() {
  mkdir("sim/out", 0755);
  testFeeds(check);
  lv_init();
  static lv_color_t buf[kW * 120];
  static lv_disp_draw_buf_t db;
  static lv_disp_drv_t dd;
  lv_disp_draw_buf_init(&db, buf, nullptr, kW * 120);
  lv_disp_drv_init(&dd);
  dd.hor_res = kW; dd.ver_res = kH; dd.draw_buf = &db; dd.flush_cb = flush;
  lv_disp_drv_register(&dd);
  static lv_indev_drv_t id;
  lv_indev_drv_init(&id);
  id.type = LV_INDEV_TYPE_POINTER;
  id.read_cb = [](lv_indev_drv_t *, lv_indev_data_t *d) {
    d->state = touching ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    d->point = touchAt;
  };
  lv_indev_drv_register(&id);

  app_manager::begin();
  run(200);
  save("1-accueil");
  check(shows("Liseuse") && shows("Dashboard"), "le launcher affiche ses tuiles");
  check(refreshes == 1, "un seul rafraîchissement à l'ouverture");

  int before = refreshes;
  run(30000);
  check(refreshes == before, "aucun rafraîchissement au repos");

  tap(400, 700);
  save("2-reglages");
  check(shows("Carte SD"), "la tuile Réglages s'ouvre");
  before = refreshes;
  tap(140, 634);
  check(light == 1 && shows("faible"), "le bouton éclairage change le niveau");
  check(refreshes == before + 1, "un appui = un seul rafraîchissement");
  tap(270, 534);
  check(shows("en cours"), "le test SPI démarre");
  bus = {hal::BusTest::Passed, 0, 1840, 0, 1312};
  run(100);
  check(shows("OK, 1840"), "le résultat du test SPI s'affiche");
  save("3-test-spi");
  before = fullRequests;
  tap(400, 722);
  check(fullRequests == before + 1, "« Nettoyer l'écran » demande un rafraîchissement complet");

  tap(40, 40);
  check(shows("Liseuse"), "le bouton retour ramène à l'accueil");

  // --- Dashboard ---
  tap(140, 700);
  check(feeds::syncs == 1 && shows("en cours") && shows("config.json"), "le dashboard s'ouvre, se synchronise et explique la configuration");
  feeds::finish("Connexion Wi-Fi impossible");
  run(100);
  check(shows("Wi-Fi impossible"), "un échec de synchro est affiché");
  save("4-dashboard-vide");
  before = refreshes;
  tap(500, 845);
  check(feeds::syncs == 2 && refreshes == before + 1, "le bouton relance la synchro");
  before = refreshes;
  feeds::finish("");
  run(200);
  check(refreshes == before + 1 && shows("Papercut") && shows("25/12 à 14:05"), "un seul rafraîchissement quand les données arrivent");
  save("5-aujourdhui");
  before = refreshes;
  run(60000);
  check(refreshes == before, "dashboard : aucun rafraîchissement au repos");
  feeds::due = true;
  run(100);
  check(feeds::syncs == 3 && shows("en cours"), "dashboard laissé ouvert : resynchronisation automatique");
  feeds::finish("");
  run(200);
  tap(270, 920);
  check(shows("Failles exploitées") && shows("CVE-2026-125615"), "onglet Cyber");
  save("6-cyber");
  tap(270, 180);
  check(shows("Scanne pour lire"), "toucher un article ouvre son QR code");
  save("7-qrcode");
  tap(270, 500);
  check(!shows("Scanne pour lire") && shows("Failles exploitées"), "toucher le QR code le ferme");
  tap(450, 920);
  check(shows("LinuxFr.org"), "onglet Tech");
  save("8-tech");
  tap(270, 180);
  feeds::finish("");
  run(200);
  check(!shows("Scanne pour lire"), "des données reçues pendant l'affichage d'un QR code ne plantent pas");
  tap(270, 180);
  homeFlag = true;
  run(200);
  check(shows("Liseuse"), "retour à l'accueil depuis un QR code");

  auto cycle = [] {
    tap(140, 700);
    tap(270, 920);
    tap(270, 180);
    homeFlag = true;
    run(100); tap(400, 700); homeFlag = true; run(100); };
  cycle();
  const long before200 = liveBlocks;
  for (int i = 0; i < 200; i++) cycle();
  check(shows("Liseuse"), "le bouton home ramène à l'accueil");
  check(liveBlocks == before200, "aucun bloc mémoire perdu après 200 ouvertures/fermetures");
  testReader();
  testMesh();
  testPower();
  return failures ? 1 : 0;
}
