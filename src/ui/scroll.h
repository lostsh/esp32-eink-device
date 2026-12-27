// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <lvgl.h>

namespace ui {

constexpr int kScrollWidth = 76;

// Up and down arrows with a scroll bar between them, at the right edge of a list or of a text. One press moves by a
// page: a single refresh. `first`, `shown` and `total` are in any unit (rows, lines, pixels).
// Nothing is drawn if everything fits. The callbacks receive `user`.
void scroll(lv_obj_t *parent, int x, int y, int height, int first, int shown, int total, lv_event_cb_t up,
            lv_event_cb_t down, void *user);

}  // namespace ui
