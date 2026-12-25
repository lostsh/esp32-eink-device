// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <dirent.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <memory>
#include <string>
#include <vector>

#include "hal/eink_pixels.h"
#include "hal/storage.h"
#include "reader/pager.h"
#include "reader/shelf.h"
#include "sim.h"

LV_FONT_DECLARE(font_read_regular_30)
extern int pageTurns;

namespace {

using namespace reader;

struct TestMetrics : Metrics {
  explicit TestMetrics(int scale = 1) {
    width = 480;
    height = 872;
    em = 30 * scale;
    lineHeight = 41 * scale;
    baseline = 30 * scale;
    titleHeight = 49 * scale;
    titleBaseline = 38 * scale;
    this->scale = scale;
  }
  int advance(Face, uint32_t cp, uint32_t next) const override {
    return scale * lv_font_get_glyph_width(&font_read_regular_30, cp, next);
  }
  int scale;
};

double now() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

struct Reading {
  std::string error, title, text;
  int pages = 0;
  bool contiguous = true, inside = true;
  long steps = 0;
  double slowest = 0;  // ms per step
};

bool prepare(Pager &pager, Reading &r) {
  for (long guard = 0; guard < 400000; guard++) {
    if (pager.failed()) return false;
    const double start = now();
    const bool more = pager.step();
    r.slowest = std::max(r.slowest, now() - start);
    r.steps++;
    if (!more) return true;
  }
  return false;
}

// Reads a book to the end, checking that pages follow each other and fit in the text area.
Reading readBook(const std::string &path, int maxPages = 100000, bool keep = false) {
  Reading r;
  Book book(path);
  while (book.step()) {
    if (++r.steps > 200000) {
      r.error = "endless opening";
      return r;
    }
  }
  r.title = book.title();
  if (book.error()) {
    r.error = book.error();
    return r;
  }
  TestMetrics metrics;
  Pager pager(book, metrics);
  pager.goTo(0, 0);
  size_t chapter = 0;
  uint32_t end = 0;
  while (r.pages < maxPages) {
    if (!prepare(pager, r) || !pager.page()) {
      r.error = "impossible page";
      break;
    }
    const Page &p = *pager.page();
    if (p.chapter == chapter ? p.start != end : p.start != 0) r.contiguous = false;
    chapter = p.chapter;
    end = p.end;
    for (const Run &run : p.runs) {
      const char *c = p.text.data() + run.at, *stop = c + run.size;
      int x = run.x;
      while (c < stop) {
        const uint32_t cp = nextUtf8(c, stop);
        x += metrics.advance(run.face, cp, 0);
      }
      if (run.x < 0 || x > metrics.width + 6 || run.y > metrics.height) r.inside = false;
      if (keep) r.text += p.text.substr(run.at, run.size) + (run.x + 1 > 0 ? " " : "");
    }
    r.pages++;
    if (pager.atEnd()) break;
    pager.turn(1);
  }
  return r;
}

bool has(const Reading &r, const char *text) { return r.text.find(text) != std::string::npos; }

std::string inBooks(const char *name) { return std::string("/books/") + name; }

void testPixels() {
  // Copy of epd_draw_pixel() and _rotate() (lib/epdiy/src/epdiy.c), EPD_ROT_INVERTED_PORTRAIT rotation.
  const auto reference = [](int x, int y, uint8_t color, uint8_t *fb) {
    const int px = y, py = 540 - x - 1;
    if (px < 0 || px >= 960 || py < 0 || py >= 540) return;
    uint8_t *at = &fb[py * 960 / 2 + px / 2];
    if (px % 2)
      *at = (*at & 0x0F) | (color & 0xF0);
    else
      *at = (*at & 0xF0) | (color >> 4);
  };
  std::vector<uint8_t> a(960 * 540 / 2, 0x5A), b = a;
  std::vector<lv_color_t> px(540 * 960);
  srand(1);
  bool same = true;
  for (int i = 0; i < 300; i++) {
    lv_area_t r;
    r.x1 = i ? rand() % 540 : 0;
    r.x2 = i ? r.x1 + rand() % (540 - r.x1) : 539;
    r.y1 = i ? rand() % 960 : 0;
    r.y2 = i ? r.y1 + rand() % std::min(130, 960 - r.y1) : 959;
    for (lv_color_t &c : px) c.full = rand() % 4 == 0 ? 0xFFFF : rand();
    const lv_color_t *p = px.data();
    for (int y = r.y1; y <= r.y2; y++)
      for (int x = r.x1; x <= r.x2; x++) reference(x, y, lv_color_brightness(*p++), a.data());
    display::blitInvertedPortrait(r, px.data(), b.data());
    same = same && a == b;
  }
  check(same, "reader: direct pixel writes identical to epd_draw_pixel()");
}

void testEngine() {
  const Reading complete = readBook(inBooks("complet.epub"), 1000, true);
  check(complete.error.empty() && complete.title == "Trois textes & quelques formes", "reader: EPUB title");
  check(complete.contiguous && complete.inside && complete.pages > 8, "reader: continuous pages, no overflow");
  check(has(complete, "Félicité.") && has(complete, "Fin.") && !has(complete, "caché"),
        "reader: complete text, scripts and SVG ignored");
  check(has(complete, "Œuvre, ") && has(complete, "naïve, ") && has(complete, "été, ") && has(complete, "fin, ") &&
            has(complete, "&abc;") && has(complete, "note¹².") && has(complete, "3\u00A0<\u00A04"),
        "reader: entities, ligatures, decomposed accents and superscripts");
  check(has(complete, "* * * ") && has(complete, "•\u00A0du beurre") && !has(complete, "demanda-t- "),
        "reader: scene break, bullet before a paragraph, whole \"-t-elle\"");

  const Reading english = readBook(inBooks("Anglais - epub2.epub"), 1000, true);
  check(english.error.empty() && english.pages >= 5 && has(english, "extraordinarily"),
        "reader: uncompressed EPUB 2, encoded paths");
  check(readBook(inBooks("police-brouillee.epub")).error.empty(), "reader: obfuscated fonts accepted");
  check(readBook(inBooks("drm.epub")).error.find("DRM") != std::string::npos, "reader: DRM reported");
  for (const char *name : {"tronque.epub", "vide.epub", "pas-un-zip.epub", "sans-chapitre.epub", "repertoire-faux.epub",
                           "utf16.txt", "absent.epub"})
    check(!readBook(inBooks(name)).error.empty(), (std::string("reader: clean refusal of ") + name).c_str());
  const Reading broken = readBook(inBooks("abime.epub"), 1000, true);
  check(broken.error.empty() && has(broken, "unreadable") && has(broken, "Fin."),
        "reader: damaged chapter reported, the rest can be read");
  const Reading images = readBook(inBooks("que-des-images.epub"));
  check(images.error.empty() && images.pages == 1, "reader: book without text");

  for (const char *name : {"notes.txt", "latin1.txt", "gutenberg.txt"}) {
    const Reading t = readBook(inBooks(name), 1000, true);
    check(t.error.empty() && t.contiguous && t.inside && has(t, "Félicité.") && has(t, "l’Évêque"),
          (std::string("reader: ") + name).c_str());
  }
  for (const char *name : {"bombe.epub", "profond.epub", "table-enorme.epub", "enorme.epub", "un-seul-paragraphe.epub",
                           "lourd.epub", "long.txt", "sans-espace.txt"}) {
    const double start = now();
    const Reading h = readBook(inBooks(name), 700);
    printf("      %s: %d pages, %ld steps, slowest %.1f ms, total %.0f ms\n", name, h.pages, h.steps, h.slowest,
           now() - start);
    check(h.error.empty() && h.pages > 0 && h.contiguous && h.inside, (std::string("reader: ") + name).c_str());
  }
}

// Going back from anywhere, changing size: no text skipped.
void testNavigation() {
  for (const char *name : {"complet.epub", "enorme.epub", "long.txt"}) {
    Book book(inBooks(name));
    while (book.step()) {
    }
    TestMetrics metrics;
    Pager pager(book, metrics);
    Reading r;
    pager.goTo(book.chapterCount() - 1, 60000);
    prepare(pager, r);
    bool ok = pager.page() != nullptr;
    for (int i = 0; ok && i < 60; i++) {
      const size_t chapter = pager.page()->chapter;
      const uint32_t start = pager.page()->start, revision = pager.revision();
      pager.turn(-1);
      ok = prepare(pager, r);
      if (pager.revision() == revision) break;  // start of the book
      const Page &p = *pager.page();
      ok = ok &&
           (p.chapter == chapter ? p.start < start && (p.start == 0 || p.end <= start + 200) : p.last && start == 0);
      if (p.chapter == chapter && p.end < start) {
        // A heading was pushed to the next page: that page must start there.
        pager.turn(1);
        prepare(pager, r);
        ok = ok && pager.page()->start <= start;
        pager.turn(-1);
        prepare(pager, r);
      }
    }
    check(ok, (std::string("reader: going back in ") + name).c_str());

    pager.goTo(book.chapterCount() - 1, 700);
    prepare(pager, r);
    const uint32_t before = pager.page()->start;
    metrics = TestMetrics(2);
    pager.relayout();
    prepare(pager, r);
    const bool kept = pager.page()->start <= before && pager.page()->end > before;
    metrics = TestMetrics(1);
    pager.goTo(pager.page()->chapter, before);
    prepare(pager, r);
    check(kept && pager.page()->start == before, "reader: the position survives a size change");
  }

  Book book(inBooks("enorme.epub"));
  while (book.step()) {
  }
  TestMetrics metrics;
  Pager pager(book, metrics);
  Reading r;
  pager.goToEntry(book.toc().size() - 1);
  prepare(pager, r);
  check(pager.page() && pager.page()->text.compare(0, 6, "Partie") == 0 &&
            pager.page()->toc == static_cast<int>(book.toc().size()) - 1,
        "reader: jump to an anchor at the end of a 5 MB chapter");
}

// Changes random bytes in a valid book: no crash, no endless loop.
void testFuzz() {
  std::string data;
  storage::read(inBooks("complet.epub"), data, 1 << 20);
  const char *count = getenv("FUZZ");
  const int rounds = count ? atoi(count) : 200;
  int opened = 0;
  srand(7);
  for (int i = 0; i < rounds; i++) {
    std::string mutant = data;
    for (int n = 1 + rand() % 12; n > 0; n--) mutant[rand() % mutant.size()] = static_cast<char>(rand());
    if (rand() % 4 == 0) mutant.resize(rand() % mutant.size());
    storage::write("/cache/fuzz.epub", mutant);
    const Reading r = readBook("/cache/fuzz.epub", 60);
    opened += r.error.empty();
    if (r.error == "endless opening" || r.error == "impossible page" || !r.inside) {
      storage::write("/cache/fuzz-failure.epub", mutant);
      check(false, "reader: mutated book (see sim/sd/cache/fuzz-failure.epub)");
      return;
    }
  }
  storage::remove("/cache/fuzz.epub");
  printf("      %d mutated books, %d still readable\n", rounds, opened);
  check(true, "reader: randomly mutated books");
}

void home() {
  homeFlag = true;
  run(100);
}

void openReader() { tap(140, 300); }

void testApp() {
  storage::remove("/cache/reader.txt");
  rename("sim/sd/books", "sim/sd/hidden");
  openReader();
  check(shows("No books"), "reader: message when there are no books");
  save("reader-empty");
  tap(270, 800);
  check(shows("Dashboard"), "reader: back to the home screen from the message");
  rename("sim/sd/hidden", "sim/sd/books");

  // Keep only ordinary books for the captures.
  openReader();
  check(shows("Reader") && shows("1 / 3"), "reader: paged library");
  save("reader-1-library");
  int before = refreshes;
  tap(450, 910);
  check(shows("2 / 3") && refreshes == before + 1, "reader: next list page in one refresh");
  before = refreshes;
  run(60000);
  check(refreshes == before, "reader: no refresh at rest in the library");
  tap(100, 910);

  // complet.epub is the fourth in the list (abime, Anglais, bombe, complet).
  before = refreshes;
  tap(270, 84 + 3 * 97 + 40);
  run(200);
  check(shows("Un cœur simple") && shows("%") && refreshes == before + 1, "reader: the book opens in one refresh");
  save("reader-2-page");
  before = refreshes;
  pageTurns = 0;
  tap(500, 500);
  check(refreshes == before + 1 && pageTurns == 1, "reader: one page = one refresh");
  save("reader-3-page2");
  before = refreshes;
  run(60000);
  check(refreshes == before, "reader: no refresh at rest while reading");
  std::string saved;
  storage::read("/cache/reader.txt", saved);
  check(saved.find("complet.epub") != std::string::npos, "reader: position saved at rest");
  tap(40, 500);
  tap(40, 500);
  before = refreshes;
  tap(270, 500);
  check(shows("Contents") && refreshes == before + 1, "reader: menu in the center");
  save("reader-4-menu");
  before = refreshes;
  tap(412, 342);
  run(100);
  check(!shows("Library") && refreshes == before + 1, "reader: large size in one refresh");
  save("reader-5-large");
  tap(270, 500);
  tap(128, 342);
  save("reader-6-small");
  tap(270, 500);
  tap(270, 438);
  check(shows("Formes diverses") && shows("Le pour et le contre"), "reader: table of contents");
  save("reader-7-contents");
  before = refreshes;
  tap(270, 84 + 4 * 77 + 30);
  run(100);
  check(shows("Formes diverses") && !shows("Un écueil fuyant") && refreshes == before + 1, "reader: jump to a chapter");
  save("reader-8-shapes");
  tap(500, 500);
  save("reader-9-shapes2");
  tap(270, 500);
  tap(270, 530);
  check(shows("Trois textes & quelques formes") && shows("Gustave Flaubert") && shows(" %"),
        "reader: started book, with its progress");
  save("reader-10-started");

  // The started book now comes first; the home button saves the exact page.
  tap(270, 130);
  tap(500, 500);
  home();
  storage::read("/cache/reader.txt", saved);
  const std::string line = saved.substr(0, saved.find('\n'));
  openReader();
  tap(270, 130);
  home();
  storage::read("/cache/reader.txt", saved);
  check(saved.substr(0, saved.find('\n')) == line && line.find("\t0\t") != std::string::npos,
        "reader: exact resume after the home button");

  // End of the book: the menu opens instead of doing nothing.
  openReader();
  tap(270, 130);
  for (int i = 0; i < 12 && !shows("Resume"); i++) tap(500, 500);
  check(shows("Resume") && shows("100 %"), "reader: menu after the last page");
  tap(270, 530);
  tap(450, 910);
  tap(450, 910);
  check(shows("Done"), "reader: finished book marked \"Done\"");
  save("reader-11-read");
  home();

  // Refused book, then back.
  openReader();
  tap(270, 84 + 3 * 97 + 40);  // drm.epub: complet.epub, finished, is now at the end
  check(shows("DRM"), "reader: message for a protected book");
  save("reader-12-drm");
  tap(270, 800);
  check(shows("Reader") && shows("1 / 3"), "reader: back to the library after a refusal");
  home();

  // Back requested while the target page, far into a big chapter, is still being prepared.
  storage::remove("/cache/reader.txt");
  openReader();
  tap(270, 84 + 5 * 97 + 40);  // enorme.epub
  run(3000);
  tap(270, 500);
  tap(270, 438);
  for (int i = 0; i < 30; i++) tap(450, 910);
  tap(270, 84 + 30, 35, 35);
  tap(45, 42, 35, 35);
  const bool loading = shows("Partie");
  run(20000);
  save("reader-13-back");
  check(loading && !shows("Contents") && shows(" %"), "reader: back while a distant page is being prepared");
  home();

  const auto cycle = [](int row) {
    openReader();
    tap(270, 84 + row * 97 + 40);
    tap(500, 500);
    tap(500, 500);
    tap(40, 500);
    tap(270, 500);
    tap(412, 342);
    tap(270, 500);
    tap(270, 438);
    home();
  };
  storage::remove("/cache/reader.txt");
  cycle(3);
  cycle(0);
  storage::read("/cache/reader.txt", saved);
  check(saved.find("complet.epub") != std::string::npos, "reader: the loop does open a book");
  const long blocks = liveBlocks;
  for (int i = 0; i < 40; i++) cycle(0);
  check(liveBlocks == blocks, "reader: no memory block lost after 40 openings/closings");
  for (int row = 0; row < 8; row++) cycle(row);

  // Random presses, home at any moment, including with a finger down or a book opening.
  const char *count = getenv("FUZZ");
  srand(11);
  static lv_indev_data_t finger;
  static lv_indev_drv_t drv;
  lv_indev_drv_init(&drv);
  drv.type = LV_INDEV_TYPE_POINTER;
  drv.read_cb = [](lv_indev_drv_t *, lv_indev_data_t *d) {
    d->point = finger.point;
    d->state = finger.state;
  };
  lv_indev_t *indev = lv_indev_drv_register(&drv);
  for (int i = count ? atoi(count) : 300; i > 0; i--) {
    if (shows("Dashboard")) openReader();
    finger.point = {static_cast<lv_coord_t>(rand() % 540), static_cast<lv_coord_t>(rand() % 960)};
    finger.state = LV_INDEV_STATE_PRESSED;
    run(5 * (rand() % 12));
    if (rand() % 6 == 0) homeFlag = true;
    finger.state = LV_INDEV_STATE_RELEASED;
    run(5 * (rand() % 40));
  }
  lv_indev_delete(indev);
  home();
  check(shows("Dashboard"), "reader: home from every book and random presses");
}

}  // namespace

void testReader() {
  if (system("python3 sim/make_books.py") != 0) return check(false, "reader: test books built");
  const long blocks = liveBlocks;
  testPixels();
  testEngine();
  testNavigation();
  testFuzz();
  check(liveBlocks == blocks, "reader: no memory block lost by the engine");
  testApp();
}
