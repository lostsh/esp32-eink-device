// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

// MeshCore only uses it for functions that are never called here.
class Stream {
 public:
  virtual ~Stream() = default;
  virtual size_t readBytes(uint8_t *, size_t) { return 0; }
  virtual size_t write(const uint8_t *, size_t) { return 0; }
  virtual size_t print(const char *) { return 0; }
  virtual size_t print(char) { return 0; }
  virtual size_t println() { return 0; }
};
