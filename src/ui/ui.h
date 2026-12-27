// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>

namespace ui {

void styleScreen(lv_obj_t *screen);
// Title bar (back, time, title, battery); returns the content area.
lv_obj_t *buildFrame(lv_obj_t *screen, const char *title, bool backButton);
// The whole screen, without a title bar.
lv_obj_t *buildFullScreen(lv_obj_t *screen);
// Updates the bar's battery, at most once per minute, and the time.
void updateFrame();
// Touch screen asleep: the title bar says how to wake it. No effect without a title bar.
void showAsleep(bool asleep);

// Transparent container, without border or scrolling.
lv_obj_t *box(lv_obj_t *parent);
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, const char *text);
lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t onClick, void *user = nullptr);
// One of the tabs at the bottom of an app, white on black if active. The caller makes it clickable.
constexpr int kTabHeight = 84;
lv_obj_t *tab(lv_obj_t *parent, const char *name, int x, int y, int width, bool active);
// Head of a page opened from another one: a back arrow and a title of this width.
constexpr int kHeadHeight = 92;
void head(lv_obj_t *parent, const char *title, int width, lv_event_cb_t back, void *user);
// Only redraws if the text changes: every invalidation costs a refresh.
void setText(lv_obj_t *label, const char *text);

}  // namespace ui
