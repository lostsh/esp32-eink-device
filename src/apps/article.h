// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// An article of the dashboard over the list: its text from the SD card, and its QR code.
#include <memory>
#include <vector>

#include "feeds/model.h"
#include "reader/chapter.h"
#include "ui/book_page.h"

namespace apps {

class Article {
 public:
  // `source`: name of the site. `onClose` receives `user` when the back button is pressed.
  Article(lv_obj_t *root, const feeds::Item &item, const char *source, bool french, lv_event_cb_t onClose, void *user);
  // Removes it from the screen. Useless when the whole app closes. May be called from `onClose`.
  void close();

 private:
  bool load(bool french);
  void show();
  void showText();
  void showCode();
  void turn(int direction);
  lv_obj_t *paragraph(const lv_font_t *font, const std::string &text, int lines);

  const feeds::Item item_;
  const char *const source_;
  const lv_event_cb_t onClose_;
  void *const user_;
  lv_obj_t *panel_, *content_ = nullptr;
  bool code_ = false;  // the QR code is shown

  std::unique_ptr<reader::Chapter> text_;  // nullptr if there is no text
  ui::BookMetrics metrics_;
  std::unique_ptr<reader::Layout> layout_;
  reader::Page page_;
  std::vector<uint32_t> before_;  // starts of the previous pages
};

}  // namespace apps
