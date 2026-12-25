// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// ZIP archive read in blocks. The directory is loaded once, then each entry is a stream.
#include <memory>
#include <vector>

#include "hal/storage.h"

namespace reader {

// Byte stream read only once. One call costs at most one block read and 32 KB decompressed.
class Source {
 public:
  virtual ~Source() = default;
  virtual size_t read(char *out, size_t size) = 0;  // 0: end or error
  virtual bool failed() const = 0;
};

// Part of a file. Shares the file with other streams, hence the repositioning.
class FileRange : public Source {
 public:
  FileRange(std::shared_ptr<storage::File> file, uint32_t begin, uint32_t end);
  size_t read(char *out, size_t size) override;
  bool failed() const override { return failed_; }

 private:
  std::shared_ptr<storage::File> file_;
  uint32_t at_, end_;
  bool failed_ = false;
};

class Zip {
 public:
  struct Entry {
    uint64_t name;  // hash(path, case-insensitive)
    uint32_t header, packed, size, crc;
    uint8_t method;
    bool encrypted;
  };

  explicit Zip(std::shared_ptr<storage::File> file) : file_(std::move(file)) {}
  // Advances the directory reading; false when done, see ok().
  bool step();
  bool ok() const { return stage_ == Ready; }

  const std::vector<Entry> &entries() const { return entries_; }
  int find(const std::string &path) const;        // -1 if missing
  std::unique_ptr<Source> open(int entry) const;  // nullptr if unreadable

 private:
  enum Stage { FindEnd, ReadDirectory, Ready, Failed };
  bool findEnd();
  bool readDirectory();

  std::shared_ptr<storage::File> file_;
  std::vector<Entry> entries_;
  std::vector<uint8_t> buffer_;
  Stage stage_ = FindEnd;
  uint32_t scanned_ = 0;        // end-of-file bytes already searched
  uint32_t at_ = 0, left_ = 0;  // rest of the directory
  uint32_t count_ = 0;
};

}  // namespace reader
