// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>

namespace messaging {

// Copies a text received by radio, hence hostile: invalid bytes replaced with "?", line breaks
// with spaces, invisible characters removed, cut between two characters.
// `size` includes the final zero. Returns the length written.
size_t clean(char *out, size_t size, const char *in);

}  // namespace messaging
