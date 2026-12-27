// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "book_page.h"

LV_FONT_DECLARE(font_read_italic_26)
LV_FONT_DECLARE(font_read_bold_26)
LV_FONT_DECLARE(font_read_italic_30)
LV_FONT_DECLARE(font_read_bold_30)
LV_FONT_DECLARE(font_read_italic_36)
LV_FONT_DECLARE(font_read_bold_36)

namespace ui {

static int baselineOf(const lv_font_t *f, int height) {
  return (height - f->line_height) / 2 + f->line_height - f->base_line;
}

void BookMetrics::setSize(int size) {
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
  em = s.em;
  lineHeight = s.line;
  titleHeight = s.title;
  baseline = baselineOf(faces[reader::Regular], lineHeight);
  titleBaseline = baselineOf(faces[reader::Heading], titleHeight);
}

int BookMetrics::advance(reader::Face face, uint32_t cp, uint32_t next) const {
  return lv_font_get_glyph_width(faces[face], cp, next);
}

void drawPage(lv_draw_ctx_t *ctx, const reader::Page &page, const BookMetrics &metrics, int x, int y) {
  lv_draw_label_dsc_t dsc;
  lv_draw_label_dsc_init(&dsc);
  dsc.color = lv_color_black();
  for (const reader::Run &run : page.runs) {
    const lv_font_t *font = metrics.faces[run.face];
    lv_point_t at;
    at.y = y + run.y - (font->line_height - font->base_line);
    if (at.y > ctx->clip_area->y2 || at.y + font->line_height < ctx->clip_area->y1) continue;
    at.x = x + run.x;
    dsc.font = font;
    const char *p = page.text.data() + run.at, *end = p + run.size;
    for (uint32_t cp = p < end ? reader::nextUtf8(p, end) : 0; cp;) {
      const uint32_t next = p < end ? reader::nextUtf8(p, end) : 0;
      lv_draw_letter(ctx, &dsc, &at, cp);
      at.x += lv_font_get_glyph_width(font, cp, next);
      cp = next;
    }
  }
}

}  // namespace ui
