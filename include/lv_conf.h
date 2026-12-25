// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LV_CONF_H
#define LV_CONF_H
// Only the differences from the LVGL 8.4 defaults are listed here.
#include <stdint.h>

#define LV_COLOR_DEPTH 16

#define LV_MEM_CUSTOM 1
#ifdef ARDUINO
#define LV_MEM_CUSTOM_INCLUDE "esp32-hal-psram.h"
#define LV_MEM_CUSTOM_ALLOC ps_malloc
#define LV_MEM_CUSTOM_FREE free
#define LV_MEM_CUSTOM_REALLOC ps_realloc
#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "Arduino.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (millis())
#else
#define LV_MEM_CUSTOM_INCLUDE "sim_mem.h"
#define LV_MEM_CUSTOM_ALLOC sim_malloc
#define LV_MEM_CUSTOM_FREE sim_free
#define LV_MEM_CUSTOM_REALLOC sim_realloc
#define LV_TICK_CUSTOM 0
#endif

#define LV_DISP_DEF_REFR_PERIOD 30
#define LV_INDEV_DEF_READ_PERIOD 20

// No theme: LVGL themes animate presses, and every intermediate
// state would cost an e-ink refresh.
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_BASIC 0
#define LV_USE_THEME_MONO 0

#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_CUSTOM_DECLARE \
  LV_FONT_DECLARE(font_ui_22)  \
  LV_FONT_DECLARE(font_ui_24)  \
  LV_FONT_DECLARE(font_ui_32)  \
  LV_FONT_DECLARE(font_digits_48) \
  LV_FONT_DECLARE(font_digits_72) \
  LV_FONT_DECLARE(font_icons_96)
#define LV_FONT_DEFAULT &font_ui_32

#define LV_USE_QRCODE 1
#define LV_BUILD_EXAMPLES 0

#endif
