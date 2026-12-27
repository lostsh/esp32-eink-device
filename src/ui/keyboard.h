// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>

#include <string>

namespace ui {

// Full-screen input, AZERTY keyboard. The app keeps it in a unique_ptr, calls update()
// from its onUpdate(), and destroys it once finished, or in onExit().
class Keyboard {
 public:
  enum class Outcome { Editing, Confirmed, Cancelled };

  // `maxBytes`: maximum length in UTF-8 bytes, like the protocol limits. `cancel`: what leaving without confirming
  // does.
  Keyboard(lv_obj_t *parent, const char *title, const char *confirm, std::string text, size_t maxBytes,
           const char *cancel = "Cancel");
  ~Keyboard();
  Keyboard(const Keyboard &) = delete;
  Keyboard &operator=(const Keyboard &) = delete;

  Outcome update();
  const std::string &text() const { return text_; }

 private:
  enum Shift { Lower, Once, Locked };

  static void onDraw(lv_event_t *e);
  static void onTouch(lv_event_t *e);
  int keyAt(const lv_point_t &point) const;
  lv_area_t areaOf(int key) const;
  void type(int key);
  void insert(const char *character);
  void erase();
  void touched();
  void show();

  lv_obj_t *panel_, *keys_, *label_, *count_;
  std::string text_;
  const size_t maxBytes_;
  Outcome outcome_ = Outcome::Editing;
  int page_ = 0;
  Shift shift_ = Lower, shownShift_ = Lower;
  // Last touch point read.
  bool down_ = false;
  int key_ = -1;
  lv_point_t point_ = {};
  // Text or shift state changed but not shown yet.
  bool stale_ = false;
  uint32_t staleSince_ = 0, typedAt_ = 0, releasedAt_ = 0;
};

}  // namespace ui
