// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "png.h"

#include <stdlib.h>
#include <string.h>
#include <tinfl.h>

#include <algorithm>
#include <new>

#include "map.h"

namespace map {

struct PngDecoder::Work {
  tinfl_decompressor inflator;
  uint8_t window[TINFL_LZ_DICT_SIZE];
  uint8_t lines[2][1 + 4 * kTile];  // filter, then the pixels; the line being read and the previous one
  uint8_t gray[256];                // of each color of the palette, or of each level
  uint8_t *out;                     // next line of the result
  size_t windowAt, lineAt, lineSize;
  int row, depth, color, channels;
  bool done;
};

enum { kGray = 0, kRgb = 2, kPalette = 3, kGrayAlpha = 4, kRgba = 6 };

static uint32_t u32(const uint8_t *p) { return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint8_t luminance(const uint8_t *rgb) { return (77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2]) >> 8; }
static uint8_t onWhite(uint8_t gray, uint8_t alpha) { return 255 - (255 - gray) * alpha / 255; }

PngDecoder::PngDecoder() : work_(new(std::nothrow) Work) {}
PngDecoder::~PngDecoder() = default;

Png PngDecoder::header(const uint8_t *ihdr) {
  if (u32(ihdr) != kTile || u32(ihdr + 4) != kTile) return Png::OtherSize;
  Work &w = *work_;
  w.depth = ihdr[8];
  w.color = ihdr[9];
  w.channels = w.color == kRgba ? 4 : w.color == kRgb ? 3 : w.color == kGrayAlpha ? 2 : 1;
  const bool indexed = w.color == kGray || w.color == kPalette;
  const bool known = indexed ? w.depth == 1 || w.depth == 2 || w.depth == 4 || w.depth == 8
                             : w.depth == 8 && (w.color == kRgb || w.color == kGrayAlpha || w.color == kRgba);
  if (!known || ihdr[10] || ihdr[11] || ihdr[12]) return Png::Unsupported;  // the last one: interlaced
  w.lineSize = 1 + kTile * w.channels * w.depth / 8;
  w.lineAt = w.windowAt = w.row = 0;
  w.done = false;
  memset(w.lines, 0, sizeof w.lines);
  const int highest = (1 << w.depth) - 1;
  for (int i = 0; i < 256; i++) w.gray[i] = w.color == kGray ? std::min(i, highest) * 255 / highest : 0;
  tinfl_init(&w.inflator);
  return Png::Ok;
}

bool PngDecoder::palette(const uint8_t *data, size_t size) {
  if (size % 3 || size > 3 * 256) return false;
  if (work_->color == kPalette)
    for (size_t i = 0; i < size / 3; i++) work_->gray[i] = luminance(data + 3 * i);
  return true;
}

bool PngDecoder::transparency(const uint8_t *data, size_t size) {
  if (work_->color == kPalette) {
    if (size > 256) return false;
    for (size_t i = 0; i < size; i++) work_->gray[i] = onWhite(work_->gray[i], data[i]);
  } else if (work_->color == kGray) {
    if (size != 2) return false;
    work_->gray[data[1]] = 255;
  }
  return true;
}

bool PngDecoder::unfilter() {
  Work &w = *work_;
  uint8_t *line = w.lines[w.row % 2] + 1;
  const uint8_t *above = w.lines[(w.row + 1) % 2] + 1;
  const size_t size = w.lineSize - 1, pixel = w.channels;
  switch (line[-1]) {
    case 0:
      return true;
    case 1:
      for (size_t i = pixel; i < size; i++) line[i] += line[i - pixel];
      return true;
    case 2:
      for (size_t i = 0; i < size; i++) line[i] += above[i];
      return true;
    case 3:
      for (size_t i = 0; i < size; i++) line[i] += ((i < pixel ? 0 : line[i - pixel]) + above[i]) / 2;
      return true;
    case 4:
      for (size_t i = 0; i < size; i++) {
        const int a = i < pixel ? 0 : line[i - pixel], b = above[i], c = i < pixel ? 0 : above[i - pixel];
        const int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
        line[i] += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      return true;
    default:
      return false;
  }
}

void PngDecoder::convert(uint8_t *gray) const {
  const Work &w = *work_;
  const uint8_t *in = w.lines[w.row % 2] + 1;
  if (w.channels == 1) {
    const int perByte = 8 / w.depth, mask = (1 << w.depth) - 1;
    for (int i = 0; i < kTile; i++) gray[i] = w.gray[in[i / perByte] >> (8 - w.depth * (i % perByte + 1)) & mask];
    return;
  }
  for (int i = 0; i < kTile; i++, in += w.channels) {
    const uint8_t level = w.channels == 2 ? in[0] : luminance(in);
    gray[i] = w.channels == 3 ? level : onWhite(level, in[w.channels - 1]);
  }
}

bool PngDecoder::inflate(const uint8_t *data, size_t size) {
  Work &w = *work_;
  for (tinfl_status status = TINFL_STATUS_HAS_MORE_OUTPUT; status == TINFL_STATUS_HAS_MORE_OUTPUT;) {
    if (w.done) return true;
    size_t in = size, out = TINFL_LZ_DICT_SIZE - w.windowAt;
    status = tinfl_decompress(&w.inflator, data, &in, w.window, w.window + w.windowAt, &out,
                              TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_COMPUTE_ADLER32 | TINFL_FLAG_HAS_MORE_INPUT);
    if (status < 0) return false;
    w.done = status == TINFL_STATUS_DONE;
    data += in;
    size -= in;
    const uint8_t *from = w.window + w.windowAt;
    w.windowAt = (w.windowAt + out) % TINFL_LZ_DICT_SIZE;
    while (out > 0) {
      // More lines than announced: a small file could produce hundreds of megabytes.
      if (w.row == kTile) return false;
      const size_t n = std::min(out, w.lineSize - w.lineAt);
      memcpy(w.lines[w.row % 2] + w.lineAt, from, n);
      from += n;
      out -= n;
      w.lineAt += n;
      if (w.lineAt < w.lineSize) break;
      if (!unfilter()) return false;
      convert(w.out);
      w.out += kTile;
      w.lineAt = 0;
      w.row++;
    }
  }
  return true;
}

Png PngDecoder::decode(const uint8_t *data, size_t size, uint8_t *gray) {
  static constexpr uint8_t kSignature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  static constexpr size_t kHeader = 8 + 13;  // length, type, IHDR
  if (size < sizeof kSignature || memcmp(data, kSignature, sizeof kSignature) != 0) return Png::OtherFormat;
  size_t at = sizeof kSignature;
  if (size - at < kHeader + 4 || u32(data + at) != 13 || memcmp(data + at + 4, "IHDR", 4) != 0) return Png::Damaged;
  const Png result = header(data + at + 8);
  if (result != Png::Ok) return result;
  work_->out = gray;
  at += kHeader + 4;
  // The checksums of the chunks are not read: that of the pixels is enough.
  while (size - at >= 12) {
    const uint32_t length = u32(data + at);
    const uint8_t *type = data + at + 4, *content = data + at + 8;
    if (length > size - at - 12) return Png::Damaged;
    at += length + 12;
    bool ok = true;
    if (memcmp(type, "PLTE", 4) == 0)
      ok = palette(content, length);
    else if (memcmp(type, "tRNS", 4) == 0)
      ok = transparency(content, length);
    else if (memcmp(type, "IDAT", 4) == 0)
      ok = inflate(content, length);
    else if (memcmp(type, "IEND", 4) == 0)
      break;
    if (!ok) return Png::Damaged;
  }
  return work_->done && work_->row == kTile ? Png::Ok : Png::Damaged;
}

}  // namespace map
