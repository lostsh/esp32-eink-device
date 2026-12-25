// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Simulator allocator: counts live blocks, to detect leaks between apps.
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *sim_malloc(size_t size);
void sim_free(void *ptr);
void *sim_realloc(void *ptr, size_t size);
#ifdef __cplusplus
}
#endif
