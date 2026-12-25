// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>

#include <algorithm>

#include "apps.h"
#include "core/app_manager.h"
#include "feeds/text.h"
#include "hal/display.h"
#include "hal/hal.h"
#include "reader/pager.h"
#include "reader/shelf.h"
#include "ui/ui.h"

LV_FONT_DECLARE(font_read_regular_26)
LV_FONT_DECLARE(font_read_italic_26)
LV_FONT_DECLARE(font_read_bold_26)
LV_FONT_DECLARE(font_read_regular_30)
LV_FONT_DECLARE(font_read_italic_30)
LV_FONT_DECLARE(font_read_bold_30)
LV_FONT_DECLARE(font_read_regular_36)
LV_FONT_DECLARE(font_read_italic_36)
LV_FONT_DECLARE(font_read_bold_36)

namespace apps {
namespace {

constexpr int kWidth = 540, kHeight = 960;
constexpr int kMarginX = 30, kMarginTop = 34, kFooter = 54;
constexpr int kBar = 84, kSide = 170;  // "previous page" and "next page" zones
constexpr uint32_t kSlowMs = 600;      // beyond this, the wait is announced
constexpr uint32_t kSaveIdleMs = 20000;
constexpr int kSaveTurns = 8;

class LvMetrics : public reader::Metrics {
 public:
  void setSize(int size) {
    struct Size {
      const lv_font_t *faces[reader::FaceCount];
      int em, line, title;
    };
    static const Size kSizes[] = {
        {{&font_read_regular_26, &font_read_italic_26, &font_read_bold_26, &font_read_bold_30}, 26, 36, 42},
        {{&font_read_regular_30, &font_read_italic_30, &font_read_bold_30, &font_read_bold_36}, 30, 41, 49},
        {{&font_read_regular_36, &font_read_italic_36, &font_read_bold_36, &font_read_bold_36}, 36, 49, 49},
    };
    const Size &s = kSizes[size];
    for (int i = 0; i < reader::FaceCount; i++) faces[i] = s.faces[i];
    width = kWidth - 2 * kMarginX;
    height = kHeight - kMarginTop - kFooter;
    em = s.em;
    lineHeight = s.line;
    titleHeight = s.title;
    baseline = baselineOf(faces[reader::Regular], lineHeight);
    titleBaseline = baselineOf(faces[reader::Heading], titleHeight);
  }
  int advance(reader::Face face, uint32_t cp, uint32_t next) const override {
    return lv_font_get_glyph_width(faces[face], cp, next);
  }
  const lv_font_t *faces[reader::FaceCount];

 private:
  static int baselineOf(const lv_font_t *f, int height) {
    return (height - f->line_height) / 2 + f->line_height - f->base_line;
  }
};

class Reader : public App {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    shelf_.load();
    showLibrary();
  }

  void onUpdate() override {
    // A page that is ready is shown before preparing the next ones.
    const uint32_t start = lv_tick_get();
    for (int i = 0; i < 16 && working() && !pageChanged() && lv_tick_elaps(start) < 12; i++) work();
    if (pageChanged()) showPage();
    if (waitingSince_ && !slowShown_ && lv_tick_elaps(waitingSince_) > kSlowMs) {
      slowShown_ = true;
      showMessage(opening_ ? "Opening the book…" : "Loading…", false);
    }
    if (unsaved_ > 0 && view_ == Reading && (unsaved_ >= kSaveTurns || lv_tick_elaps(turnedAt_) > kSaveIdleMs) &&
        !working())
      save();
  }

  void onExit() override { save(); }
  bool busy() const override { return working(); }

 private:
  enum View { Library, Reading, Contents, Message };

  // --- Background work ---

  bool working() const { return opening_ || pagerBusy_; }
  bool pageChanged() const { return pager_ && pager_->page() && pager_->revision() != shown_; }

  void work() {
    if (opening_) {
      if (book_->step()) return;
      opening_ = false;
      if (book_->error()) return showError(book_->error());
      progress_ = shelf_.find(path_, book_->fileSize());
      progress_.title = feeds::displayable(book_->title());
      progress_.author = feeds::displayable(book_->author());
      metrics_.setSize(progress_.size);
      pager_.reset(new reader::Pager(*book_, metrics_));
      pager_->goTo(progress_.chapter, progress_.position);
      shown_ = pager_->revision();
      pagerBusy_ = true;
      return;
    }
    pagerBusy_ = pager_->step();
    if (pager_->failed()) showError("Not enough memory to show this book.");
  }

  void wait() {
    pagerBusy_ = pager_ != nullptr;
    waitingSince_ = lv_tick_get() | 1;
    slowShown_ = false;
  }

  void open(const std::string &path) {
    path_ = path;
    book_.reset(new reader::Book(path));
    opening_ = true;
    wait();
  }

  void close() {
    save();
    pager_.reset();
    book_.reset();
    opening_ = pagerBusy_ = false;
    waitingSince_ = 0;
  }

  void save() {
    if (unsaved_ == 0) return;
    unsaved_ = 0;
    shelf_.remember(progress_);
  }

  // --- Views ---

  void clear(View view) {
    // May be called from the event of an object in the view: it is destroyed afterwards.
    if (content_) {
      lv_obj_add_flag(content_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_del_async(content_);
    }
    if (view != view_) hal::requestQualityRefresh();
    menu_ = nullptr;
    content_ = ui::box(root_);
    lv_obj_set_size(content_, kWidth, kHeight);
    view_ = view;
  }

  void addBar(const char *title, lv_event_cb_t onBack) {
    lv_obj_t *bar = ui::box(content_);
    lv_obj_set_size(bar, kWidth, kBar);
    lv_obj_set_style_border_width(bar, 3, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_t *back = ui::box(bar);
    lv_obj_set_size(back, 90, kBar);
    onClick(back, onBack);
    lv_obj_center(ui::label(back, &font_ui_32, LV_SYMBOL_LEFT));
    lv_obj_center(ui::label(bar, &font_ui_32, title));
  }

  // Paged list: the library and the table of contents.
  void showList(View view, const char *title, lv_event_cb_t onBack, int count, int rowHeight, int first) {
    static constexpr int kButtons = 92;
    clear(view);
    addBar(title, onBack);
    const int all = (kHeight - kBar) / rowHeight, some = (kHeight - kBar - kButtons) / rowHeight;
    listStep_ = count <= all ? all : some;
    listFirst_ = first / listStep_ * listStep_;
    for (int i = listFirst_; i < count && i < listFirst_ + listStep_; i++) {
      lv_obj_t *row = ui::box(content_);
      lv_obj_set_pos(row, 0, kBar + (i - listFirst_) * rowHeight);
      lv_obj_set_size(row, kWidth, rowHeight);
      lv_obj_set_style_border_width(row, 1, 0);
      lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_color(row, lv_color_hex(0x888888), 0);
      lv_obj_set_user_data(row, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
      onClick(row, [](lv_event_t *e) {
        self(e)->select(
            static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)))));
      });
      if (view == Library)
        fillBook(row, books_[i]);
      else
        fillEntry(row, i);
    }
    if (count <= all) return;
    char text[24];
    snprintf(text, sizeof text, "%d / %d", listFirst_ / listStep_ + 1, (count + listStep_ - 1) / listStep_);
    lv_obj_align(ui::label(content_, &font_ui_24, text), LV_ALIGN_BOTTOM_MID, 0, -32);
    if (listFirst_ > 0)
      lv_obj_align(listButton("Previous", [](lv_event_t *e) { self(e)->flip(-1); }), LV_ALIGN_BOTTOM_LEFT, 16, -8);
    if (listFirst_ + listStep_ < count)
      lv_obj_align(listButton("Next", [](lv_event_t *e) { self(e)->flip(1); }), LV_ALIGN_BOTTOM_RIGHT, -16, -8);
  }

  lv_obj_t *listButton(const char *text, lv_event_cb_t onPress) {
    lv_obj_t *b = ui::button(content_, text, onPress, this);
    lv_obj_set_width(b, 190);
    return b;
  }

  void flip(int direction) {
    const int first = listFirst_ + direction * listStep_;
    if (view_ == Library)
      showLibrary(first);
    else
      showContents(first);
  }

  void select(int index) {
    if (view_ == Contents) {
      pager_->goToEntry(index);
      wait();
    } else if (!opening_) {
      open(books_[index].path);
    }
  }

  void showLibrary(int first = 0) {
    if (!hal::status().sd)
      return showMessage(
          "No SD card.\n\nCopy your books (EPUB or TXT) to a \"books\" folder on an SD card "
          "formatted as FAT32, insert it, then restart.",
          true);
    if (view_ != Library || books_.empty()) books_ = shelf_.books();
    if (books_.empty())
      return showMessage(
          "No books on the SD card.\n\nCopy EPUB or TXT files to a \"books\" folder "
          "or to the root of the card.",
          true);
    showList(Library, "Reader", [](lv_event_t *) { app_manager::goHome(); }, books_.size(), 97, first);
  }

  static lv_obj_t *line(lv_obj_t *parent, const lv_font_t *font, const std::string &text, int x, int y, int width) {
    lv_obj_t *l = ui::label(parent, font, text.c_str());
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, width, lv_font_get_line_height(font));
    return l;
  }

  static void fillBook(lv_obj_t *row, const reader::ShelfItem &book) {
    const int width = book.progress ? 390 : 492;
    line(row, &font_ui_24, feeds::displayable(book.title), 24, 16, width);
    lv_obj_set_style_text_color(line(row, &font_ui_22, feeds::displayable(book.detail), 24, 50, width),
                                lv_color_hex(0x444444), 0);
    if (!book.progress) return;
    char text[16];
    snprintf(text, sizeof text, book.progress->percent >= 100 ? "Done" : "%d %%", book.progress->percent);
    lv_obj_align(ui::label(row, &font_ui_32, text), LV_ALIGN_RIGHT_MID, -24, 0);
  }

  void showContents(int first) {
    showList(Contents, "Contents", [](lv_event_t *e) { self(e)->showPage(); }, book_->toc().size(), 77, first);
  }

  int tocIndex() const { return pager_->page() ? std::max(0, pager_->page()->toc) : 0; }

  void fillEntry(lv_obj_t *row, int index) {
    const bool here = pager_->page() && pager_->page()->toc == index;
    const int indent = 24 + 28 * book_->toc()[index].level;
    lv_obj_t *l = line(row, &font_ui_24, feeds::displayable(book_->tocTitle(index)), indent, 23, kWidth - 24 - indent);
    if (!here) return;
    lv_obj_set_style_bg_color(row, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
  }

  void showError(const char *text) {
    close();
    showMessage(text, true);
  }

  void showMessage(const char *text, bool withBack) {
    const bool library = withBack && !path_.empty();
    clear(Message);
    lv_obj_t *l = ui::label(content_, &font_ui_24, text);
    lv_obj_set_width(l, 440);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, withBack ? -60 : 0);
    if (!withBack) return;
    path_.clear();
    lv_obj_t *b = ui::button(
        content_, library ? "Library" : "Home",
        library ? +[](lv_event_t *e) { self(e)->showLibrary(); } : +[](lv_event_t *) { app_manager::goHome(); }, this);
    lv_obj_set_width(b, 300);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -120);
  }

  // --- Page ---

  void showPage() {
    if (!pager_ || !pager_->page()) return;  // still being prepared: it will show once ready
    const reader::Page &page = *pager_->page();
    waitingSince_ = 0;
    if (pager_->revision() != shown_) {
      shown_ = pager_->revision();
      progress_.chapter = page.chapter;
      progress_.position = page.start;
      progress_.percent = page.percent;
      turnedAt_ = lv_tick_get();
      unsaved_++;
      if (view_ == Reading && !menu_) display::requestPageTurn();
    }
    if (view_ != Reading || menu_) {
      clear(Reading);
      onClick(content_, [](lv_event_t *e) { self(e)->onTap(LV_EVENT_CLICKED); });
      lv_obj_add_event_cb(content_, [](lv_event_t *e) { self(e)->onTap(LV_EVENT_PRESSED); }, LV_EVENT_PRESSED, this);
      lv_obj_add_event_cb(
          content_, [](lv_event_t *e) { self(e)->draw(lv_event_get_draw_ctx(e)); }, LV_EVENT_DRAW_MAIN, this);
      chapterLabel_ = line(content_, &font_ui_22, "", kMarginX, kHeight - 40, 390);
      percentLabel_ = line(content_, &font_ui_22, "", kWidth - kMarginX - 80, kHeight - 40, 80);
      lv_obj_set_style_text_align(percentLabel_, LV_TEXT_ALIGN_RIGHT, 0);
      for (lv_obj_t *l : {chapterLabel_, percentLabel_}) lv_obj_set_style_text_color(l, lv_color_hex(0x444444), 0);
      if (page.runs.empty()) {
        lv_obj_t *l = ui::label(content_, &font_ui_24, "No text to show: this book may contain only images.");
        lv_obj_set_width(l, 440);
        lv_obj_center(l);
      }
    }
    ui::setText(chapterLabel_, feeds::displayable(page.toc >= 0 && !book_->isText() ? book_->tocTitle(page.toc)
                                                                                    : progress_.title.c_str())
                                   .c_str());
    char text[16];
    snprintf(text, sizeof text, "%d %%", page.percent);
    ui::setText(percentLabel_, text);
    lv_obj_invalidate(content_);
  }

  // Turning the page reacts on touch-down; the menu waits for the release, otherwise its buttons
  // would receive the end of the same press.
  void onTap(lv_event_code_t code) {
    if (menu_) {
      if (code == LV_EVENT_CLICKED) showPage();
      return;
    }
    lv_point_t p;
    lv_indev_get_point(lv_indev_get_act(), &p);
    const int direction = p.x < kSide ? -1 : p.x >= kWidth - kSide ? 1 : 0;
    const bool turns = direction < 0 || (direction > 0 && !pager_->atEnd());
    if (code == LV_EVENT_PRESSED) {
      turned_ = turns;
      if (!turns) return;
      pager_->turn(direction);
      wait();
      if (!pager_->waiting()) waitingSince_ = 0;
    } else if (!turned_ && !turns) {
      showMenu();  // in the center, or after the last page
    }
  }

  void draw(lv_draw_ctx_t *ctx) const {
    const reader::Page *page = pager_ ? pager_->page() : nullptr;
    if (!page) return;
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.color = lv_color_black();
    for (const reader::Run &run : page->runs) {
      const lv_font_t *font = metrics_.faces[run.face];
      lv_point_t at;
      at.y = kMarginTop + run.y - (font->line_height - font->base_line);
      if (at.y > ctx->clip_area->y2 || at.y + font->line_height < ctx->clip_area->y1) continue;
      at.x = kMarginX + run.x;
      dsc.font = font;
      const char *p = page->text.data() + run.at, *end = p + run.size;
      for (uint32_t cp = p < end ? reader::nextUtf8(p, end) : 0; cp;) {
        const uint32_t next = p < end ? reader::nextUtf8(p, end) : 0;
        lv_draw_letter(ctx, &dsc, &at, cp);
        at.x += lv_font_get_glyph_width(font, cp, next);
        cp = next;
      }
    }
  }

  // --- Menu ---

  void showMenu() {
    menu_ = ui::box(content_);
    lv_obj_set_size(menu_, 460, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(menu_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(menu_, 24, 0);
    lv_obj_set_style_pad_row(menu_, 16, 0);
    lv_obj_set_style_bg_color(menu_, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(menu_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(menu_, 3, 0);
    lv_obj_set_style_radius(menu_, 16, 0);
    lv_obj_add_flag(menu_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(menu_);

    lv_obj_t *title = line(menu_, &font_ui_24, progress_.title, 0, 0, 406);
    lv_point_t size;
    lv_txt_get_size(&size, progress_.title.c_str(), &font_ui_24, 0, 0, 406, LV_TEXT_FLAG_NONE);
    if (size.y > lv_font_get_line_height(&font_ui_24))
      lv_obj_set_height(title, 2 * lv_font_get_line_height(&font_ui_24));
    if (!progress_.author.empty()) line(menu_, &font_ui_22, progress_.author, 0, 0, 406);

    static const lv_font_t *const kSamples[] = {&font_read_regular_26, &font_read_regular_30, &font_read_regular_36};
    lv_obj_t *sizes = ui::box(menu_);
    lv_obj_set_size(sizes, 406, 84);
    for (int i = 0; i < 3; i++) {
      lv_obj_t *b = ui::button(
          sizes, "Aa",
          [](lv_event_t *e) { self(e)->setSize(static_cast<int>(lv_obj_get_index(lv_event_get_current_target(e)))); },
          this);
      lv_obj_set_size(b, 122, 84);
      lv_obj_set_x(b, i * 142);
      lv_obj_t *sample = lv_obj_get_child(b, 0);
      lv_obj_set_style_text_font(sample, kSamples[i], 0);
      if (i != progress_.size) continue;
      lv_obj_set_style_bg_color(b, lv_color_black(), 0);
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_set_style_text_color(sample, lv_color_white(), 0);
    }
    if (!book_->toc().empty())
      menuButton("Contents", [](lv_event_t *e) { self(e)->showContents(self(e)->tocIndex()); });
    menuButton("Library", [](lv_event_t *e) {
      self(e)->close();
      self(e)->showLibrary();
    });
    menuButton("Home", [](lv_event_t *) { app_manager::goHome(); });
    menuButton("Resume reading", [](lv_event_t *e) { self(e)->showPage(); });
  }

  void menuButton(const char *text, lv_event_cb_t onPress) {
    lv_obj_set_width(ui::button(menu_, text, onPress, this), 406);
  }

  void setSize(int size) {
    if (size == progress_.size) return showPage();
    progress_.size = size;
    metrics_.setSize(size);
    pager_->relayout();
    wait();
  }

  void onClick(lv_obj_t *o, lv_event_cb_t cb) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, this);
  }
  static Reader *self(lv_event_t *e) { return static_cast<Reader *>(lv_event_get_user_data(e)); }

  lv_obj_t *root_ = nullptr, *content_ = nullptr, *menu_ = nullptr, *chapterLabel_ = nullptr, *percentLabel_ = nullptr;
  View view_ = Message;
  reader::Shelf shelf_;
  std::vector<reader::ShelfItem> books_;
  int listFirst_ = 0, listStep_ = 1;

  std::string path_;
  LvMetrics metrics_;
  std::unique_ptr<reader::Book> book_;
  std::unique_ptr<reader::Pager> pager_;
  reader::Progress progress_;
  bool opening_ = false, pagerBusy_ = false, slowShown_ = false, turned_ = false;
  uint32_t shown_ = 0, waitingSince_ = 0, turnedAt_ = 0;
  int unsaved_ = 0;  // pages turned since the last save
};

}  // namespace

// FontAwesome glyph: book-open.
const AppInfo reader = {"Reader", "\xEF\x94\x98", []() -> App * { return new Reader; }, true};

}  // namespace apps
