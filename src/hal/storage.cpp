// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage.h"

#include <Arduino.h>
#include <SD.h>
#include <fcntl.h>
#include <unistd.h>

#include "hal.h"
#include "spi_bus.h"

namespace storage {

static constexpr size_t kBlock = 4096;
static const std::string kMount = "/sd";  // default of SD.begin()

class SdFile : public File {
 public:
  explicit SdFile(fs::File file) : file_(file), size_(file.size()) {}
  ~SdFile() override {
    spi_bus::Lock lock;
    file_.close();
  }

  size_t read(void *out, size_t size) override {
    auto *to = static_cast<uint8_t *>(out);
    size_t done = 0;
    while (done < size) {
      const size_t want = min(size - done, kBlock);
      spi_bus::Lock lock;
      const size_t n = file_.read(to + done, want);
      done += n;
      if (n != want) break;
    }
    return done;
  }

  bool seek(uint32_t position) override {
    spi_bus::Lock lock;
    return file_.seek(position);
  }

  uint32_t size() const override { return size_; }

 private:
  fs::File file_;
  uint32_t size_;
};

std::unique_ptr<File> open(const std::string &path) {
  if (!hal::status().sd) return nullptr;
  spi_bus::Lock lock;
  fs::File file = SD.open(path.c_str());
  if (!file || file.isDirectory()) return nullptr;
  return std::unique_ptr<File>(new SdFile(file));
}

bool list(const std::string &directory, std::vector<Entry> &out) {
  out.clear();
  if (!hal::status().sd) return false;
  fs::File dir;
  {
    spi_bus::Lock lock;
    dir = SD.open(directory.c_str());
    if (!dir || !dir.isDirectory()) return false;
  }
  for (;;) {
    spi_bus::Lock lock;
    fs::File entry = dir.openNextFile();
    if (!entry) break;
    out.push_back({entry.name(), static_cast<uint32_t>(entry.size()), entry.isDirectory()});
    entry.close();
  }
  spi_bus::Lock lock;
  dir.close();
  return true;
}

static std::string temporary(const std::string &path) { return path + ".tmp"; }

static bool readExact(const std::string &path, std::string &out, size_t maxSize) {
  const std::unique_ptr<File> file = open(path);
  if (!file || file->size() > maxSize) return false;
  out.resize(file->size());
  return file->read(&out[0], out.size()) == out.size();
}

bool read(const std::string &path, std::string &out, size_t maxSize) {
  return readExact(path, out, maxSize) || readExact(temporary(path), out, maxSize);
}

bool write(const std::string &path, const std::string &data) {
  if (!hal::status().sd) return false;
  const std::string tmp = temporary(path);
  fs::File file;
  {
    spi_bus::Lock lock;
    const size_t slash = path.rfind('/');
    // Without a card each attempt blocks for 0.3 s: stop at the first one.
    if (slash != std::string::npos && slash > 0 && !SD.mkdir(path.substr(0, slash).c_str())) return false;
    file = SD.open(tmp.c_str(), FILE_WRITE);
    if (!file) return false;
  }
  size_t done = 0;
  while (done < data.size()) {
    const size_t want = min(data.size() - done, kBlock);
    spi_bus::Lock lock;
    if (file.write(reinterpret_cast<const uint8_t *>(data.data()) + done, want) != want) break;
    done += want;
  }
  spi_bus::Lock lock;
  // The last bytes only leave here, and a full card is not reported: the size tells.
  file.flush();
  const bool whole = done == data.size() && (data.empty() || file.size() == data.size());
  file.close();
  if (!whole) {
    SD.remove(tmp.c_str());
    return false;
  }
  SD.remove(path.c_str());
  return SD.rename(tmp.c_str(), path.c_str());
}

// Without fs::File, which hides the errors of flush() and close(): a lost write would pass for a success.
bool writeAt(const std::string &path, uint32_t offset, const std::string &data) {
  if (!hal::status().sd) return false;
  const std::string real = kMount + path;
  int file;
  {
    spi_bus::Lock lock;
    file = ::open(real.c_str(), O_RDWR);
    if (file < 0 && !offset) {
      const size_t slash = path.rfind('/');
      if (slash != std::string::npos && slash > 0) SD.mkdir(path.substr(0, slash).c_str());
      file = ::open(real.c_str(), O_RDWR | O_CREAT | O_EXCL, 0666);  // O_CREAT alone creates nothing on FAT
    }
    if (file < 0) return false;
    // Beyond the end, FAT would fill the gap with whatever the card contained.
    const off_t size = lseek(file, 0, SEEK_END);
    if (size < 0 || offset > static_cast<uint32_t>(size) || lseek(file, offset, SEEK_SET) < 0) {
      ::close(file);
      return false;
    }
  }
  size_t done = 0;
  while (done < data.size()) {
    const size_t want = min(data.size() - done, kBlock);
    spi_bus::Lock lock;
    if (::write(file, data.data() + done, want) != static_cast<ssize_t>(want)) break;
    done += want;
  }
  spi_bus::Lock lock;
  const bool synced = fsync(file) == 0;
  return ::close(file) == 0 && synced && done == data.size();
}

bool remove(const std::string &path) {
  if (!hal::status().sd) return false;
  spi_bus::Lock lock;
  SD.remove(temporary(path).c_str());
  return SD.remove(path.c_str());
}

}  // namespace storage
