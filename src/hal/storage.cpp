// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage.h"

#include <Arduino.h>
#include <SD.h>
#include <fcntl.h>
#include <ff.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "hal.h"
#include "spi_bus.h"

namespace storage {

static constexpr size_t kBlock = 4096;
static const std::string kMount = "/sd";  // default of SD.begin()
static const std::string kDrive = "0:";   // the same for FatFs: the only FAT volume

static int openAt(const std::string &path, uint32_t *size) {
  const int file = ::open((kMount + path).c_str(), O_RDONLY);
  struct stat status;
  if (file < 0) return -1;
  if (fstat(file, &status) != 0) {
    ::close(file);
    return -1;
  }
  *size = status.st_size;
  return file;
}

// Without fs::File: its buffered seek() reads the start of the file again each time, and goes through the whole
// allocation table twice, which takes a long time in a map of several hundred megabytes.
class SdFile : public File {
 public:
  SdFile(const std::string &path, int file, uint32_t size) : path_(path), size_(size), file_(file) {}
  ~SdFile() override {
    spi_bus::Lock lock;
    close();
  }

  size_t read(void *out, size_t size) override {
    auto *to = static_cast<uint8_t *>(out);
    size_t done = 0;
    bool again = true;
    while (done < size) {
      const size_t want = min(size - done, kBlock);
      ssize_t n;
      {
        spi_bus::Lock lock;
        n = valid() ? ::read(file_, to + done, want) : -1;
      }
      if (n > 0) {
        done += n;
        position_ += n;
      }
      if (n == static_cast<ssize_t>(want)) continue;
      if (position_ >= size_ || !again || !reopen()) break;
      again = false;
    }
    return done;
  }

  bool seek(uint32_t position) override {
    if (position > size_) return false;
    const uint32_t from = position < position_ ? 0 : position_;
    position_ = position;
    return go(from) || reopen();
  }

  uint32_t size() const override { return size_; }

 private:
  static constexpr uint32_t kHop = 16 * 1024 * 1024;
  static constexpr uint32_t kRetryMs = 3000;

  // To position_, in several steps: the bus is not held while the allocation table of a large file is read.
  bool go(uint32_t from) {
    for (;;) {
      from = position_ - from > kHop ? (from / kHop + 1) * kHop : position_;
      spi_bus::Lock lock;
      // Compared as unsigned: beyond 2 GB, off_t is negative.
      if (!valid() || static_cast<uint32_t>(lseek(file_, from, SEEK_SET)) != from) return false;
      if (from == position_) return true;
    }
  }

  // Once the card was started again, the number may be the one of another file.
  bool valid() const { return file_ >= 0 && start_ == hal::status().sdStarts; }

  void close() {
    if (valid()) ::close(file_);
    file_ = -1;
  }

  // After an error, or once the card was removed, FatFs refuses this file for good, even with the card back.
  // Without a card each attempt takes a second or two: not at every read.
  bool reopen() {
    if (millis() - triedAt_ < kRetryMs) return false;
    uint32_t size = 0;
    {
      spi_bus::Lock lock;
      close();
      file_ = openAt(path_, &size);
      if (file_ < 0 && hal::mountSd()) file_ = openAt(path_, &size);
      start_ = hal::status().sdStarts;
      if (file_ >= 0 && size != size_) {  // another card
        ::close(file_);
        file_ = -1;
      }
    }
    triedAt_ = millis();
    return file_ >= 0 && go(0);
  }

  const std::string path_;
  const uint32_t size_;
  int file_;  // -1: the card is missing
  uint32_t start_ = hal::status().sdStarts;
  uint32_t position_ = 0, triedAt_ = millis() - kRetryMs;
};

std::unique_ptr<File> open(const std::string &path) {
  if (!hal::status().sd) return nullptr;
  spi_bus::Lock lock;
  uint32_t size;
  const int file = openAt(path, &size);
  if (file < 0) return nullptr;
  return std::unique_ptr<File>(new SdFile(path, file, size));
}

// Without fs::File: for each file, openNextFile() looks for its name from the start of the folder, twice. That takes
// several seconds with 200 tracks.
bool list(const std::string &directory, std::vector<Entry> &out) {
  out.clear();
  if (!hal::status().sd) return false;
  FF_DIR dir;
  FILINFO file;
  {
    spi_bus::Lock lock;
    if (f_opendir(&dir, (kDrive + directory).c_str()) != FR_OK) return false;
  }
  FRESULT result;
  for (;;) {
    spi_bus::Lock lock;
    result = f_readdir(&dir, &file);
    if (result != FR_OK || !file.fname[0]) break;
    out.push_back({file.fname, static_cast<uint32_t>(file.fsize), (file.fattrib & AM_DIR) != 0});
  }
  spi_bus::Lock lock;
  f_closedir(&dir);
  // The order of the folder is that of the free places when the files were copied.
  std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
  return result == FR_OK;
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
