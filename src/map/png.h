// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// PNG pictures of the size of a tile, turned into grays; transparent parts become white.
#include <stddef.h>
#include <stdint.h>

#include <memory>

namespace map {

enum class Png : uint8_t { Ok, OtherFormat, OtherSize, Unsupported, Damaged };

class PngDecoder {
 public:
  PngDecoder();
  ~PngDecoder();
  PngDecoder(const PngDecoder &) = delete;
  PngDecoder &operator=(const PngDecoder &) = delete;
  bool valid() const { return work_ != nullptr; }  // false: not enough memory

  // `gray` receives kTile x kTile bytes; its content is undefined after a failure.
  Png decode(const uint8_t *data, size_t size, uint8_t *gray);

 private:
  struct Work;
  Png header(const uint8_t *ihdr);
  bool palette(const uint8_t *data, size_t size);
  bool transparency(const uint8_t *data, size_t size);
  bool inflate(const uint8_t *data, size_t size);
  bool unfilter();
  void convert(uint8_t *gray) const;

  std::unique_ptr<Work> work_;
};

}  // namespace map
