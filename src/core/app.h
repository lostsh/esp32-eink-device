// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>

// An app only exists while in the foreground: it is built when opened and
// destroyed when closed, so all its memory goes back to the launcher.
// Whatever must survive (radio, storage) lives in hal/, not in an app.
class App {
 public:
  virtual ~App() = default;
  // `root` is the area below the title bar (or the whole screen, see AppInfo::fullScreen). LVGL deletes it after
  // onExit().
  virtual void onInit(lv_obj_t *root) = 0;
  virtual void onUpdate() {}
  virtual void onExit() {}
  // True while work is progressing in onUpdate(): the board does not sleep between two calls.
  virtual bool busy() const { return false; }
};

struct AppInfo {
  const char *title;
  const char *icon;  // glyph from font_icons_96
  App *(*create)();
  bool fullScreen = false;  // no title bar: `root` is the whole screen and the app handles going back
};
