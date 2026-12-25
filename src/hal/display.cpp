// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "display.h"

#include <Arduino.h>
#include <epd_highlevel.h>
#include <epdiy.h>
#include <lvgl.h>

extern "C" {
#include <board/pca9555.h>
}

#include "eink_pixels.h"
#include "pins.h"

namespace display {

// Number of updates before a full clean of the panel.
static constexpr int kUpdatesBeforeClean = 12;
// Reading: GL16 leaves white alone, so no flash, but it leaves ghosts. GC16 also drives the white
// areas and clears them in ~350 ms: a full clean (~1 s) is only rarely needed.
static constexpr int kPagesPerQuality = 6;
static constexpr int kPagesBeforeClean = 60;
static constexpr int kBufferLines = 120;
static constexpr int kTemperature = 20;  // the board exposes no usable sensor

static EpdiyHighlevelState hl;
static uint8_t *white;  // blank image, for cleaning
static bool cleanRequested = true;
static bool qualityRequested = false;
static bool pageTurn = false;
static int updates = 0;
static int pages = 0;     // pages turned since the last clean
static int failures = 0;  // consecutive failures
static lv_area_t dirty;
static bool hasDirty = false;

static bool panelPowered() { return pca9555_read_input(I2C_NUM_0, 1) & (PCA_PIN_PC16 >> 8); }

// First brings every pixel back to white with its normal waveform, then clears. Clearing
// an image directly would leave a residual DC bias in the black pixels.
static EpdDrawError clean() {
  uint8_t *image = hl.front_fb;
  hl.front_fb = white;
  const EpdDrawError err = epd_hl_update_screen(&hl, MODE_GC16, kTemperature);
  hl.front_fb = image;
  epd_clear();
  return err;
}

// Requests a full redraw after a failure, three times at most: 2, 4, then 8 s later.
static void retryLater() {
  if (failures >= 3) return;
  lv_timer_t *timer =
      lv_timer_create([](lv_timer_t *) { lv_obj_invalidate(lv_scr_act()); }, 2000 << failures++, nullptr);
  lv_timer_set_repeat_count(timer, 1);
}

static void refresh() {
  const uint32_t start = millis();
  const char *kind = "partial";

  epd_poweron();
  if (!panelPowered()) {
    epd_poweroff();
    cleanRequested = true;  // the image will be fully redrawn on the next pass
    log_e("panel power missing, image not shown");
    retryLater();
    return;
  }

  int err = EPD_DRAW_SUCCESS;
  if (pageTurn) pages++;
  if (cleanRequested || (pageTurn ? pages >= kPagesBeforeClean : updates >= kUpdatesBeforeClean)) {
    kind = "clean";
    err = clean();
    err |= epd_hl_update_screen(&hl, MODE_GC16, kTemperature);
    updates = pages = 0;
  } else if (qualityRequested || (pageTurn && pages % kPagesPerQuality == 0)) {
    kind = "full";
    err = epd_hl_update_screen(&hl, MODE_GC16, kTemperature);
    updates += !pageTurn;
  } else {
    const EpdRect rect = {dirty.x1, dirty.y1, lv_area_get_width(&dirty), lv_area_get_height(&dirty)};
    err = epd_hl_update_area(&hl, MODE_GL16, kTemperature, rect);
    updates += !pageTurn;
  }
  epd_poweroff();

  qualityRequested = pageTurn = false;
  cleanRequested = err != EPD_DRAW_SUCCESS;
  if (err != EPD_DRAW_SUCCESS) {
    log_e("e-ink refresh: error 0x%x", err);
    retryLater();
  } else {
    failures = 0;
  }
  log_i("e-ink %s refresh in %u ms", kind, millis() - start);
}

static void flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px) {
  blitInvertedPortrait(*area, px, hl.front_fb);
  if (hasDirty) {
    _lv_area_join(&dirty, &dirty, area);
  } else {
    dirty = *area;
    hasDirty = true;
  }
  // LVGL splits a render into several chunks: the panel is only driven on the last one.
  if (lv_disp_flush_is_last(drv)) {
    refresh();
    hasDirty = false;
  }
  lv_disp_flush_ready(drv);
}

void requestQuality() { qualityRequested = true; }
void requestClean() { cleanRequested = true; }
void requestPageTurn() { pageTurn = true; }
void setVcom(int millivolts) { epd_set_vcom(millivolts); }

bool begin() {
  epd_init(&epd_board_v7, &ED047TC1, EPD_LUT_1K);
  epd_set_vcom(EPD_VCOM_MV);
  epd_set_lcd_pixel_clock_MHz(17);
  epd_set_rotation(EPD_ROT_INVERTED_PORTRAIT);
  hl = epd_hl_init(EPD_BUILTIN_WAVEFORM);
  const size_t frameSize = epd_width() / 2 * epd_height();
  white = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, frameSize, MALLOC_CAP_SPIRAM));
  if (!white) return false;
  memset(white, 0xFF, frameSize);

  const int w = epd_rotated_display_width();
  const int h = epd_rotated_display_height();
  auto *buf = static_cast<lv_color_t *>(ps_malloc(w * kBufferLines * sizeof(lv_color_t)));
  if (!buf) return false;

  static lv_disp_draw_buf_t drawBuf;
  static lv_disp_drv_t drv;
  lv_disp_draw_buf_init(&drawBuf, buf, nullptr, w * kBufferLines);
  lv_disp_drv_init(&drv);
  drv.hor_res = w;
  drv.ver_res = h;
  drv.draw_buf = &drawBuf;
  drv.flush_cb = flush;
  return lv_disp_drv_register(&drv) != nullptr;
}

}  // namespace display
