// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace messaging {

// Type and version, contents, then digest: a truncated file or one in another format is refused.
std::string seal(uint32_t kind, const std::string &body);
bool unseal(uint32_t kind, const std::string &data, const char **body, size_t *size);

}  // namespace messaging
