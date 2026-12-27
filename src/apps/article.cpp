// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "article.h"

#include <string.h>

#include <algorithm>

#include "feeds/articles.h"
#include "feeds/text.h"
#include "hal/display.h"
#include "ui/scroll.h"
#include "ui/ui.h"

namespace apps {
namespace {

constexpr int kWidth = 540, kMargin = 24, kTop = 12;
constexpr int kBar = 92;  // buttons at the bottom
constexpr int kScrollX = kWidth - ui::kScrollWidth - 8;

class StringSource : public reader::Source {
 public:
  explicit StringSource(std::string text) : text_(std::move(text)) {}
  size_t read(char *out, size_t size) override {
    const size_t n = std::min(size, text_.size() - at_);
    memcpy(out, text_.data() + at_, n);
    at_ += n;
    return n;
  }
  bool failed() const override { return false; }

 private:
  const std::string text_;
  size_t at_ = 0;
};

Article *self(lv_event_t *e) { return static_cast<Article *>(lv_event_get_user_data(e)); }

std::string host(const std::string &url) {
  const size_t start = url.find("://");
  if (start == std::string::npos) return "another site";
  const std::string name = url.substr(start + 3, url.find('/', start + 3) - start - 3);
  return name.compare(0, 4, "www.") == 0 ? name.substr(4) : name;
}

}  // namespace

Article::Article(lv_obj_t *root, const feeds::Item &item, const char *source, bool french, lv_event_cb_t onClose,
                 void *user)
    : item_(item), source_(source), onClose_(onClose), user_(user), panel_(ui::box(root)) {
  lv_obj_add_flag(panel_, LV_OBJ_FLAG_FLOATING);
  lv_obj_add_flag(panel_, LV_OBJ_FLAG_CLICKABLE);  // nothing goes through to the list
  lv_obj_set_size(panel_, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(panel_, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);
  lv_obj_update_layout(panel_);
  code_ = !load(french);
  display::requestQuality();
  show();
}

void Article::close() {
  lv_obj_add_flag(panel_, LV_OBJ_FLAG_HIDDEN);  // not drawn any more: this object is about to disappear
  lv_obj_del_async(panel_);
}

bool Article::load(bool french) {
  std::string html;
  if (!feeds::readText(item_, html)) return false;
  html = "<h1>" + feeds::escapeHtml(item_.title) + "</h1><p><em>" + source_ + "<br>" + feeds::longDate(item_.date) +
         "</em></p><p>&nbsp;</p>" + html;
  const uint32_t size = html.size();
  text_.reset(new reader::Chapter(std::unique_ptr<reader::Source>(new StringSource(std::move(html))), size,
                                  reader::Chapter::Xhtml, {}));
  while (text_->pump()) {  // 64 KB at most: faster than the refresh that follows
  }
  if (text_->failed()) {
    text_.reset();
    return false;
  }
  metrics_.setSize(0);
  metrics_.width = kWidth - 2 * kMargin;
  metrics_.height = lv_obj_get_height(panel_) - kTop - kBar;
  layout_.reset(new reader::Layout(metrics_));
  layout_->setFrench(french);
  layout_->build(text_->text(), 0, page_);
  if (page_.end < text_->text().end()) {  // room for the scroll bar
    metrics_.width = kScrollX - 14 - kMargin;
    layout_->build(text_->text(), 0, page_);
  }
  return true;
}

void Article::turn(int direction) {
  uint32_t start = page_.end;
  if (direction > 0) {
    before_.push_back(page_.start);
  } else {
    if (before_.empty()) return;
    start = before_.back();
    before_.pop_back();
  }
  layout_->build(text_->text(), start, page_);
  display::requestPageTurn();
  show();
}

void Article::show() {
  // May be called from the event of a button of the old content: it is destroyed afterwards.
  if (content_) {
    lv_obj_add_flag(content_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(content_);
  }
  content_ = ui::box(panel_);
  lv_obj_set_size(content_, lv_pct(100), lv_pct(100));
  lv_obj_update_layout(content_);
  if (code_)
    showCode();
  else
    showText();

  lv_obj_t *back = ui::button(content_, LV_SYMBOL_LEFT "  List", onClose_, user_);
  lv_obj_set_width(back, 238);
  lv_obj_align(back, LV_ALIGN_BOTTOM_LEFT, kMargin, -8);
  if (!text_) return;
  lv_obj_t *other = ui::button(
      content_, code_ ? "Text" : "QR code",
      [](lv_event_t *e) {
        self(e)->code_ = !self(e)->code_;
        self(e)->show();
      },
      this);
  lv_obj_set_width(other, 238);
  lv_obj_align(other, LV_ALIGN_BOTTOM_RIGHT, -kMargin, -8);
}

void Article::showText() {
  lv_obj_add_event_cb(
      content_,
      [](lv_event_t *e) {
        lv_area_t at;
        lv_obj_get_coords(lv_event_get_target(e), &at);
        ui::drawPage(lv_event_get_draw_ctx(e), self(e)->page_, self(e)->metrics_, at.x1 + kMargin, at.y1 + kTop);
      },
      LV_EVENT_DRAW_MAIN, this);
  ui::scroll(
      content_, kScrollX, kTop, metrics_.height - kTop, page_.start, page_.end - page_.start, text_->text().end(),
      [](lv_event_t *e) { self(e)->turn(-1); }, [](lv_event_t *e) { self(e)->turn(1); }, this);
}

lv_obj_t *Article::paragraph(const lv_font_t *font, const std::string &text, int lines) {
  lv_obj_t *l = ui::label(content_, font, text.c_str());
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_point_t size;
  lv_txt_get_size(&size, text.c_str(), font, 0, 0, kWidth - 2 * kMargin, LV_TEXT_FLAG_NONE);
  lv_obj_set_size(l, kWidth - 2 * kMargin, std::min<int>(size.y, lines * lv_font_get_line_height(font)));
  return l;
}

void Article::showCode() {
  lv_obj_t *title = paragraph(&font_ui_32, item_.title, 4);
  lv_obj_set_pos(title, kMargin, 20);
  std::string about = std::string(source_) + " · " + item_.meta;
  if (!item_.comments.empty()) about += "\nComments: " + item_.comments;
  if (!text_)
    about += item_.text ? "\n\nThe text is on the SD card, but it cannot be read."
             : item_.comments.empty()
                 ? "\n\nThe text is not on the SD card yet. The next update will try again."
                 : "\n\n" + std::string(source_) + " only gives a link: the article is on " + host(item_.url) + ".";
  lv_obj_align_to(paragraph(&font_ui_24, about, 7), title, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 14);

  lv_obj_t *code = lv_qrcode_create(content_, 330, lv_color_black(), lv_color_white());
  lv_obj_align(code, LV_ALIGN_BOTTOM_MID, 0, -kBar - 60);
  const bool fits = lv_qrcode_update(code, item_.url.data(), item_.url.size()) == LV_RES_OK;
  if (!fits) lv_obj_del(code);
  lv_obj_align(ui::label(content_, &font_ui_24, fits ? "Scan to read it on your phone" : "Address too long to show"),
               LV_ALIGN_BOTTOM_MID, 0, -kBar - 14);
}

}  // namespace apps
