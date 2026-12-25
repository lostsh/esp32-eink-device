// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>

namespace feeds {

// Byte stream read only once: HTTP response on the board, file in the simulator.
// Both methods are the ones ArduinoJson expects.
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  virtual int read() = 0;  // -1 at the end
  size_t readBytes(char *buffer, size_t length) {
    size_t n = 0;
    for (int c; n < length && (c = read()) >= 0; n++) buffer[n] = static_cast<char>(c);
    return n;
  }
};

}  // namespace feeds
