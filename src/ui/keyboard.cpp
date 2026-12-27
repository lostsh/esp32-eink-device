// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "keyboard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

namespace ui {

static constexpr int kRows = 5, kRowHeight = 94;
static constexpr int kWidth = 540;
static constexpr int kMargin = 20;
// A refresh blocks touch reading: wait for a pause in typing, without
// letting the displayed text fall too far behind.
static constexpr uint32_t kPauseMs = 120, kMaxDelayMs = 900, kFreshMs = 30;
// Between two reads, a resting finger slides by a few pixels. A bigger jump is a new
// press, whose release happened during a refresh.
static constexpr int kJump = 40;

struct Key {
  uint8_t row;
  uint8_t width;  // in half-columns, 20 per row
  const char *text;
};

static constexpr char kShiftKey[] = "Shift", kEraseKey[] = "Del", kLetters[] = "abc", kDigits[] = "123",
                      kMore[] = "#+=";
static constexpr char kSpace[] = "space";

static constexpr Key kLetterPage[] = {
    {0, 2, "é"}, {0, 2, "è"},    {0, 2, "ê"}, {0, 2, "à"}, {0, 2, "â"}, {0, 2, "ù"}, {0, 2, "ç"},       {0, 2, "ô"},
    {0, 2, "î"}, {0, 2, "'"},    {1, 2, "a"}, {1, 2, "z"}, {1, 2, "e"}, {1, 2, "r"}, {1, 2, "t"},       {1, 2, "y"},
    {1, 2, "u"}, {1, 2, "i"},    {1, 2, "o"}, {1, 2, "p"}, {2, 2, "q"}, {2, 2, "s"}, {2, 2, "d"},       {2, 2, "f"},
    {2, 2, "g"}, {2, 2, "h"},    {2, 2, "j"}, {2, 2, "k"}, {2, 2, "l"}, {2, 2, "m"}, {3, 3, kShiftKey}, {3, 2, "w"},
    {3, 2, "x"}, {3, 2, "c"},    {3, 2, "v"}, {3, 2, "b"}, {3, 2, "n"}, {3, 2, "-"}, {3, 3, kEraseKey}, {4, 3, kDigits},
    {4, 2, ","}, {4, 8, kSpace}, {4, 2, "."}, {4, 2, "?"}, {4, 3, "!"},
};
static constexpr Key kDigitPage[] = {
    {0, 2, "1"}, {0, 2, "2"}, {0, 2, "3"},   {0, 2, "4"},       {0, 2, "5"},      {0, 2, "6"},  {0, 2, "7"},
    {0, 2, "8"}, {0, 2, "9"}, {0, 2, "0"},   {1, 2, "@"},       {1, 2, "#"},      {1, 2, "&"},  {1, 2, "_"},
    {1, 2, "("}, {1, 2, ")"}, {1, 2, "/"},   {1, 2, ":"},       {1, 2, ";"},      {1, 2, "\""}, {2, 2, "+"},
    {2, 2, "*"}, {2, 2, "="}, {2, 2, "%"},   {2, 2, "€"},       {2, 2, "$"},      {2, 2, "<"},  {2, 2, ">"},
    {2, 2, "«"}, {2, 2, "»"}, {3, 3, kMore}, {3, 2, "°"},       {3, 2, "["},      {3, 2, "]"},  {3, 2, "{"},
    {3, 2, "}"}, {3, 2, "'"}, {3, 2, "-"},   {3, 3, kEraseKey}, {4, 3, kLetters}, {4, 2, ","},  {4, 8, kSpace},
    {4, 2, "."}, {4, 2, "?"}, {4, 3, "!"},
};
static constexpr Key kMorePage[] = {
    {0, 2, "ë"}, {0, 2, "ï"}, {0, 2, "û"},       {0, 2, "ü"},       {0, 2, "ÿ"},      {0, 2, "œ"}, {0, 2, "æ"},
    {0, 2, "ä"}, {0, 2, "ö"}, {0, 2, "ñ"},       {1, 2, "á"},       {1, 2, "í"},      {1, 2, "ó"}, {1, 2, "ú"},
    {1, 2, "ß"}, {1, 2, "£"}, {1, 2, "§"},       {1, 2, "µ"},       {1, 2, "²"},      {1, 2, "…"}, {2, 2, "\\"},
    {2, 2, "|"}, {2, 2, "~"}, {2, 2, "^"},       {2, 2, "`"},       {2, 2, "×"},      {2, 2, "÷"}, {2, 2, "±"},
    {2, 2, "·"}, {2, 2, "•"}, {3, 3, kShiftKey}, {3, 2, "’"},       {3, 2, "“"},      {3, 2, "”"}, {3, 2, "–"},
    {3, 2, "¿"}, {3, 2, "¡"}, {3, 2, "-"},       {3, 3, kEraseKey}, {4, 3, kLetters}, {4, 2, ","}, {4, 8, kSpace},
    {4, 2, "."}, {4, 2, "?"}, {4, 3, "!"},
};

struct Page {
  const Key *keys;
  int count;
};
static constexpr Page kPages[] = {
    {kLetterPage, sizeof kLetterPage / sizeof *kLetterPage},
    {kDigitPage, sizeof kDigitPage / sizeof *kDigitPage},
    {kMorePage, sizeof kMorePage / sizeof *kMorePage},
};

static std::string upper(const char *character) {
  std::string s = character;
  if (s.size() == 1 && s[0] >= 'a' && s[0] <= 'z')
    s[0] -= 32;
  else if (s == "ÿ")
    s = "Ÿ";
  else if (s == "œ")
    s = "Œ";
  else if (s.size() == 2 && s[0] == '\xC3' && static_cast<uint8_t>(s[1]) >= 0xA0 && s != "÷")
    s[1] -= 32;
  return s;
}

Keyboard::Keyboard(lv_obj_t *parent, const char *title, const char *confirm, std::string text, size_t maxBytes,
                   const char *cancel)
    : text_(std::move(text)), maxBytes_(maxBytes) {
  panel_ = box(parent);
  lv_obj_add_flag(panel_, LV_OBJ_FLAG_FLOATING);
  lv_obj_add_flag(panel_, LV_OBJ_FLAG_CLICKABLE);  // stops touches meant for the app underneath
  lv_obj_set_size(panel_, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(panel_, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(panel_, LV_OPA_COVER, 0);

  lv_obj_t *leave = button(
      panel_, cancel,
      [](lv_event_t *e) { static_cast<Keyboard *>(lv_event_get_user_data(e))->outcome_ = Outcome::Cancelled; }, this);
  lv_obj_set_width(leave, 200);
  lv_obj_align(leave, LV_ALIGN_TOP_LEFT, kMargin, 12);
  lv_obj_t *ok = button(
      panel_, confirm,
      [](lv_event_t *e) { static_cast<Keyboard *>(lv_event_get_user_data(e))->outcome_ = Outcome::Confirmed; }, this);
  lv_obj_set_width(ok, 200);
  lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -kMargin, 12);

  lv_obj_t *head = label(panel_, &font_ui_22, title);
  lv_label_set_long_mode(head, LV_LABEL_LONG_DOT);
  lv_obj_set_size(head, 380, 28);
  lv_obj_align(head, LV_ALIGN_TOP_LEFT, kMargin, 100);
  count_ = label(panel_, &font_ui_22, "");
  lv_obj_align(count_, LV_ALIGN_TOP_RIGHT, -kMargin, 100);
  // Height follows the content: only the lines with text are refreshed.
  label_ = label(panel_, &font_ui_24, "");
  lv_obj_set_width(label_, kWidth - 2 * kMargin);
  lv_obj_set_pos(label_, kMargin, 136);

  keys_ = box(panel_);
  lv_obj_set_size(keys_, kWidth, kRows * kRowHeight);
  lv_obj_align(keys_, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(keys_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(keys_, onDraw, LV_EVENT_DRAW_MAIN, this);
  for (const lv_event_code_t code :
       {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_LONG_PRESSED_REPEAT})
    lv_obj_add_event_cb(keys_, onTouch, code, this);
  lv_obj_update_layout(panel_);  // a touch may arrive before the first display
  show();
}

Keyboard::~Keyboard() { lv_obj_del(panel_); }

Keyboard::Outcome Keyboard::update() {
  // Without a pause, display right after a press: the finger will most likely still be down at the
  // end of the refresh, and the next letter will not be missed.
  const uint32_t quiet = lv_tick_elaps(typedAt_);
  if (stale_ && ((!down_ && lv_tick_elaps(releasedAt_) >= kPauseMs) ||
                 (quiet < kFreshMs && lv_tick_elaps(staleSince_) >= kMaxDelayMs)))
    show();
  return outcome_;
}

void Keyboard::show() {
  stale_ = false;
  setText(label_, (text_ + "|").c_str());
  char count[24];
  snprintf(count, sizeof count, "%u/%u", static_cast<unsigned>(text_.size()), static_cast<unsigned>(maxBytes_));
  setText(count_, count);
  if (shownShift_ == shift_) return;
  shownShift_ = shift_;
  for (int i = 0; i < kPages[page_].count; i++) {
    if (kPages[page_].keys[i].text != kShiftKey) continue;
    const lv_area_t area = areaOf(i);
    lv_obj_invalidate_area(keys_, &area);
  }
}

// --- Keys ---------------------------------------------------------------------

lv_area_t Keyboard::areaOf(int key) const {
  const Key *keys = kPages[page_].keys;
  int left = 0;
  for (int i = key - 1; i >= 0 && keys[i].row == keys[key].row; i--) left += keys[i].width;
  lv_area_t area;
  area.x1 = keys_->coords.x1 + left * kWidth / 20;
  area.x2 = keys_->coords.x1 + (left + keys[key].width) * kWidth / 20 - 1;
  area.y1 = keys_->coords.y1 + keys[key].row * kRowHeight;
  area.y2 = area.y1 + kRowHeight - 1;
  return area;
}

int Keyboard::keyAt(const lv_point_t &point) const {
  for (int i = 0; i < kPages[page_].count; i++) {
    const lv_area_t area = areaOf(i);
    if (point.x >= area.x1 && point.x <= area.x2 && point.y >= area.y1 && point.y <= area.y2) return i;
  }
  return -1;
}

void Keyboard::onDraw(lv_event_t *e) {
  const auto *self = static_cast<Keyboard *>(lv_event_get_user_data(e));
  lv_draw_ctx_t *context = lv_event_get_draw_ctx(e);
  const Page &page = kPages[self->page_];
  for (int i = 0; i < page.count; i++) {
    lv_area_t area = self->areaOf(i), visible;
    if (!_lv_area_intersect(&visible, &area, context->clip_area)) continue;
    const char *text = page.keys[i].text;
    const bool dark = text == kShiftKey && self->shift_ != Lower;

    lv_area_increase(&area, -3, -3);
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.radius = 10;
    rect.border_width = 2;
    rect.border_color = lv_color_black();
    rect.bg_color = dark ? lv_color_black() : lv_color_white();
    lv_draw_rect(context, &rect, &area);

    lv_draw_label_dsc_t ink;
    lv_draw_label_dsc_init(&ink);
    const bool word = page.keys[i].width > 2 && strcmp(text, "!") != 0;
    ink.font = word ? &font_ui_24 : &font_ui_32;
    ink.color = dark ? lv_color_white() : lv_color_black();
    ink.align = LV_TEXT_ALIGN_CENTER;
    if (dark && self->shift_ == Locked) ink.decor = LV_TEXT_DECOR_UNDERLINE;
    area.y1 += (lv_area_get_height(&area) - lv_font_get_line_height(ink.font)) / 2;
    lv_draw_label(context, &ink, &area, text, nullptr);
  }
}

void Keyboard::onTouch(lv_event_t *e) {
  auto *self = static_cast<Keyboard *>(lv_event_get_user_data(e));
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    self->down_ = false;
    self->releasedAt_ = lv_tick_get();
    return;
  }
  if (code == LV_EVENT_LONG_PRESSED_REPEAT) {
    if (self->key_ >= 0 && kPages[self->page_].keys[self->key_].text == kEraseKey) self->erase();
    return;
  }
  // The letter is typed on touch-down: waiting for the release would lose some.
  lv_point_t point;
  lv_indev_get_point(lv_indev_get_act(), &point);
  const int key = self->keyAt(point);
  const bool jumped = key != self->key_ && abs(point.x - self->point_.x) + abs(point.y - self->point_.y) > kJump;
  self->point_ = point;
  self->down_ = true;
  if (code == LV_EVENT_PRESSING && !jumped) return;
  self->key_ = key;
  if (key >= 0) self->type(key);
}

void Keyboard::type(int key) {
  const char *text = kPages[page_].keys[key].text;
  if (text == kShiftKey) {
    shift_ = shift_ == Lower ? Once : shift_ == Once ? Locked : Lower;
    touched();
  } else if (text == kEraseKey) {
    erase();
  } else if (text == kLetters || text == kDigits || text == kMore) {
    page_ = text == kLetters ? 0 : text == kDigits ? 1 : 2;
    shift_ = shownShift_ = Lower;
    lv_obj_invalidate(keys_);
  } else if (text == kSpace) {
    insert(" ");
  } else {
    insert(shift_ == Lower ? text : upper(text).c_str());
    if (shift_ == Once) shift_ = Lower;
  }
}

void Keyboard::insert(const char *character) {
  if (text_.size() + strlen(character) > maxBytes_) return;
  text_ += character;
  touched();
}

void Keyboard::erase() {
  if (text_.empty()) return;
  while ((text_.back() & 0xC0) == 0x80 && text_.size() > 1) text_.pop_back();
  text_.pop_back();
  touched();
}

void Keyboard::touched() {
  typedAt_ = lv_tick_get();
  if (!stale_) staleSince_ = typedAt_;
  stale_ = true;
}

}  // namespace ui
