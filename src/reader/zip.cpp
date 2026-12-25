// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "zip.h"

#include <stdlib.h>
#include <string.h>
#include <tinfl.h>

#include <algorithm>

#include "text.h"

namespace reader {

static constexpr uint32_t kBlock = 4096;
static constexpr uint32_t kMaxEntries = 20000;

static uint32_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

static bool readAt(storage::File &file, uint32_t at, void *out, size_t size) {
  return file.seek(at) && file.read(out, size) == size;
}

FileRange::FileRange(std::shared_ptr<storage::File> file, uint32_t begin, uint32_t end)
    : file_(std::move(file)), at_(begin), end_(std::min(end, file_->size())) {}

size_t FileRange::read(char *out, size_t size) {
  if (failed_ || at_ >= end_) return 0;
  const size_t want = std::min<size_t>(size, end_ - at_);
  const size_t n = file_->seek(at_) ? file_->read(out, want) : 0;
  failed_ = n != want;
  at_ += n;
  return n;
}

namespace {

class Inflater : public Source {
 public:
  Inflater(std::shared_ptr<storage::File> file, const Zip::Entry &e, uint32_t data)
      : input_(std::move(file), data, data + e.packed), left_(e.size) {
    if (state_) tinfl_init(&state_->inflator);
  }
  ~Inflater() override { free(state_); }

  size_t read(char *out, size_t size) override {
    while (ready_ == 0) {
      if (failed_ || done_ || left_ == 0) return 0;
      if (!state_)
        failed_ = true;
      else
        inflate();
    }
    const size_t n = std::min(size, ready_);
    memcpy(out, state_->window + from_, n);
    from_ += n;
    ready_ -= n;
    left_ -= n;
    return n;
  }
  bool failed() const override { return failed_; }

 private:
  struct State {
    tinfl_decompressor inflator;
    uint8_t input[kBlock / 2];
    uint8_t window[TINFL_LZ_DICT_SIZE];
  };

  void inflate() {
    if (inAt_ == inSize_ && !inputDone_) {
      inAt_ = 0;
      inSize_ = input_.read(reinterpret_cast<char *>(state_->input), sizeof state_->input);
      inputDone_ = inSize_ == 0;
    }
    size_t in = inSize_ - inAt_, out = TINFL_LZ_DICT_SIZE - to_;
    const tinfl_status status =
        tinfl_decompress(&state_->inflator, state_->input + inAt_, &in, state_->window, state_->window + to_, &out,
                         inputDone_ ? 0 : TINFL_FLAG_HAS_MORE_INPUT);
    inAt_ += in;
    from_ = to_;
    to_ = (to_ + out) % TINFL_LZ_DICT_SIZE;
    // The announced size is authoritative: a malicious archive cannot produce more.
    ready_ = std::min<size_t>(out, left_);
    done_ = status == TINFL_STATUS_DONE;
    failed_ = status < 0;
  }

  FileRange input_;
  uint32_t left_;
  State *state_ = static_cast<State *>(calloc(1, sizeof(State)));
  size_t inAt_ = 0, inSize_ = 0, from_ = 0, to_ = 0, ready_ = 0;
  bool inputDone_ = false, done_ = false, failed_ = false;
};

// Reports contents shorter than announced or with a wrong checksum.
class Checked : public Source {
 public:
  Checked(std::unique_ptr<Source> source, const Zip::Entry &e)
      : source_(std::move(source)), left_(e.size), expected_(e.crc) {}
  size_t read(char *out, size_t size) override {
    const size_t n = source_->read(out, std::min<size_t>(size, left_));
    static constexpr uint32_t kTable[16] = {0,          0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
                                            0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
                                            0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    for (size_t i = 0; i < n; i++) {
      crc_ ^= static_cast<uint8_t>(out[i]);
      crc_ = crc_ >> 4 ^ kTable[crc_ & 15];
      crc_ = crc_ >> 4 ^ kTable[crc_ & 15];
    }
    left_ -= n;
    failed_ = source_->failed() || (n == 0 && (left_ > 0 || ~crc_ != expected_));
    return n;
  }
  bool failed() const override { return failed_; }

 private:
  std::unique_ptr<Source> source_;
  uint32_t left_, expected_, crc_ = ~0u;
  bool failed_ = false;
};

}  // namespace

bool Zip::step() {
  if (stage_ == FindEnd && !findEnd())
    stage_ = Failed;
  else if (stage_ == ReadDirectory && !readDirectory())
    stage_ = Failed;
  return stage_ == FindEnd || stage_ == ReadDirectory;
}

// The end record (22 bytes) may be followed by a comment of 64 KB at most.
bool Zip::findEnd() {
  const uint32_t size = file_->size();
  if (scanned_ >= size || scanned_ > 0xFFFF + 22) return false;
  const uint32_t end = std::min(size, size - scanned_ + 21);  // overlaps the previous block
  const uint32_t begin = end > kBlock ? end - kBlock : 0;
  buffer_.resize(end - begin);
  if (!readAt(*file_, begin, buffer_.data(), buffer_.size())) return false;
  scanned_ = size - begin;
  for (int i = static_cast<int>(buffer_.size()) - 22; i >= 0; i--) {
    const uint8_t *p = &buffer_[i];
    if (u32(p) != 0x06054b50) continue;
    count_ = u16(p + 10);
    left_ = u32(p + 12);
    at_ = u32(p + 16);
    if (count_ == 0 || count_ > kMaxEntries || at_ > size || left_ > size - at_) return false;
    entries_.reserve(count_);
    stage_ = ReadDirectory;
    return true;
  }
  return begin > 0;
}

bool Zip::readDirectory() {
  // A block always contains at least one complete entry, unless the name or extra field is oversized.
  buffer_.resize(std::min(left_, 2 * kBlock));
  if (!readAt(*file_, at_, buffer_.data(), buffer_.size())) return false;
  size_t used = 0;
  while (entries_.size() < count_ && buffer_.size() - used >= 46) {
    const uint8_t *p = &buffer_[used];
    if (u32(p) != 0x02014b50) return false;
    const size_t name = u16(p + 28), total = 46 + name + u16(p + 30) + u16(p + 32);
    if (buffer_.size() - used < 46 + name) break;
    const std::string path(reinterpret_cast<const char *>(p) + 46, name);
    entries_.push_back({hash(resolvePath("", path), true), u32(p + 42), u32(p + 20), u32(p + 24), u32(p + 16),
                        static_cast<uint8_t>(std::min<uint32_t>(u16(p + 10), 255)), (p[8] & 1) != 0});
    used += total;
    if (used >= buffer_.size()) break;
  }
  if (used > left_) used = left_;
  at_ += used;
  left_ -= used;
  if (entries_.size() < count_ && left_ >= 46) return used > 0;
  // An incomplete directory is still usable if the essential files are in it.
  std::stable_sort(entries_.begin(), entries_.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
  std::vector<uint8_t>().swap(buffer_);
  stage_ = Ready;
  return true;
}

int Zip::find(const std::string &path) const {
  const uint64_t name = hash(path, true);
  const auto it = std::lower_bound(entries_.begin(), entries_.end(), name,
                                   [](const Entry &e, uint64_t value) { return e.name < value; });
  return it != entries_.end() && it->name == name ? static_cast<int>(it - entries_.begin()) : -1;
}

std::unique_ptr<Source> Zip::open(int index) const {
  if (index < 0 || index >= static_cast<int>(entries_.size())) return nullptr;
  const Entry &e = entries_[index];
  uint8_t header[30];
  if (e.encrypted || (e.method != 0 && e.method != 8) || !readAt(*file_, e.header, header, sizeof header) ||
      u32(header) != 0x04034b50)
    return nullptr;
  const uint64_t data = static_cast<uint64_t>(e.header) + 30 + u16(header + 26) + u16(header + 28);
  if (data > file_->size() || e.packed > file_->size() - data) return nullptr;
  std::unique_ptr<Source> source;
  if (e.method == 0)
    source.reset(new FileRange(file_, data, data + e.packed));
  else
    source.reset(new Inflater(file_, e, data));
  return std::unique_ptr<Source>(new Checked(std::move(source), e));
}

}  // namespace reader
