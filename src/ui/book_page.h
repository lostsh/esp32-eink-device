// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pages of the reading engine (src/reader) with the reading fonts, for every app that shows a long text.
#include <lvgl.h>

#include "reader/layout.h"

LV_FONT_DECLARE(font_read_regular_26)
LV_FONT_DECLARE(font_read_regular_30)
LV_FONT_DECLARE(font_read_regular_36)

namespace ui {

// The app sets `width` and `height`.
class BookMetrics : public reader::Metrics {
 public:
  void setSize(int size);  // 0 to 2
  int advance(reader::Face face, uint32_t cp, uint32_t next) const override;
  const lv_font_t *faces[reader::FaceCount];
};

// From LV_EVENT_DRAW_MAIN. (x, y): top left corner of the text on the screen.
void drawPage(lv_draw_ctx_t *ctx, const reader::Page &page, const BookMetrics &metrics, int x, int y);

}  // namespace ui
