// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// SD card as seen by the rest of the code. No Arduino type: the simulator provides a
// version backed by the sim/sd/ folder. Each call takes and releases spi_bus::Lock itself.
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

namespace storage {

struct Entry {
  std::string name;  // without the path
  uint32_t size;
  bool directory;
};

class File {
 public:
  virtual ~File() = default;
  // Returns the number of bytes read, less than `size` at end of file or on error.
  virtual size_t read(void *out, size_t size) = 0;
  virtual bool seek(uint32_t position) = 0;
  virtual uint32_t size() const = 0;
};

// Paths are absolute: "/books/novel.epub".
std::unique_ptr<File> open(const std::string &path);  // read-only, nullptr if missing
bool list(const std::string &directory, std::vector<Entry> &out);

// Whole file. `write` creates the parent folder, writes next to the target, then renames; `read`
// finds the temporary file if the power was lost just before the rename.
bool read(const std::string &path, std::string &out, size_t maxSize = 64 * 1024);
bool write(const std::string &path, const std::string &data);
bool remove(const std::string &path);
// Overwrites the file from `offset` and extends it, without a temporary file: for logs that grow.
// Creates the file and its parent folder if missing (`offset` must then be 0).
bool writeAt(const std::string &path, uint32_t offset, const std::string &data);

}  // namespace storage
