// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Simulator SD card: the sim/sd/ folder.
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

#include <algorithm>

#include "hal/storage.h"
#include "storage_sim.h"

namespace storage {

bool sim::failing = false;
int sim::sectorsLeft = -1;
int sim::written = 0;
uint32_t sim::freeBytes = UINT32_MAX;
uint32_t sim::readSectors = 0, sim::readCalls = 0, sim::tableSectors = 0;

static constexpr uint32_t kSector = 512;

static std::string real(const std::string &path) { return "sim/sd" + path; }

class HostFile : public File {
 public:
  HostFile(FILE *f, uint32_t size) : f_(f), size_(size) {}
  ~HostFile() override { fclose(f_); }
  size_t read(void *out, size_t size) override {
    if (sim::failing) return 0;
    const size_t n = fread(out, 1, size, f_);
    if (n > 0) sim::readSectors += (at_ + n - 1) / kSector - at_ / kSector + 1;
    sim::readCalls++;
    at_ += n;
    return n;
  }
  bool seek(uint32_t position) override {
    if (sim::failing || position > size_ || fseek(f_, position, SEEK_SET) != 0) return false;
    const uint32_t from = at_ / kCluster, to = position / kCluster;
    const uint32_t links = to >= from ? to - from : to;
    sim::tableSectors += (links + 127) / 128;
    at_ = position;
    return true;
  }
  uint32_t size() const override { return size_; }

 private:
  static constexpr uint32_t kCluster = 32768;
  FILE *f_;
  uint32_t size_, at_ = 0;
};

std::unique_ptr<File> open(const std::string &path) {
  struct stat st;
  if (sim::failing || stat(real(path).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return nullptr;
  FILE *f = fopen(real(path).c_str(), "rb");
  if (!f) return nullptr;
  return std::unique_ptr<File>(new HostFile(f, st.st_size));
}

bool list(const std::string &directory, std::vector<Entry> &out) {
  out.clear();
  if (sim::failing) return false;
  DIR *dir = opendir(real(directory).c_str());
  if (!dir) return false;
  while (const dirent *e = readdir(dir)) {
    const std::string name = e->d_name;
    struct stat st;
    if (name == "." || name == ".." || stat(real(directory + "/" + name).c_str(), &st) != 0) continue;
    out.push_back({name, static_cast<uint32_t>(st.st_size), S_ISDIR(st.st_mode)});
  }
  closedir(dir);
  std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
  return true;
}

static bool readExact(const std::string &path, std::string &out, size_t maxSize) {
  const std::unique_ptr<File> file = open(path);
  if (!file || file->size() > maxSize) return false;
  out.resize(file->size());
  return file->read(&out[0], out.size()) == out.size();
}

bool read(const std::string &path, std::string &out, size_t maxSize) {
  return readExact(path, out, maxSize) || readExact(path + ".tmp", out, maxSize);
}

// True if the card still accepts a sector; see storage_sim.h.
static bool sector() {
  if (sim::sectorsLeft == 0) sim::failing = true;
  if (sim::failing) return false;
  if (sim::sectorsLeft > 0) sim::sectorsLeft--;
  sim::written++;
  return true;
}

// FAT: the data first, sector by sector, then the directory entry that holds the size.
static bool put(FILE *f, uint32_t offset, const std::string &data) {
  fseek(f, 0, SEEK_END);
  const uint32_t oldSize = ftell(f);
  bool full = false;
  std::string hidden;  // beyond the old size: invisible until the directory entry is written
  for (size_t at = 0; at < data.size() && !full;) {
    size_t n = std::min<size_t>(data.size() - at, kSector - (offset + at) % kSector);
    const size_t inside = offset + at < oldSize ? std::min<size_t>(n, oldSize - offset - at) : 0;
    if (n - inside > sim::freeBytes) {
      n = inside + sim::freeBytes;
      full = true;
    }
    if (sim::freeBytes != UINT32_MAX) sim::freeBytes -= n - inside;
    if (!sector()) return false;
    fseek(f, offset + at, SEEK_SET);
    fwrite(data.data() + at, 1, inside, f);
    hidden.append(data, at + inside, n - inside);
    at += n;
  }
  if (!sector()) return false;
  fseek(f, 0, SEEK_END);
  return fwrite(hidden.data(), 1, hidden.size(), f) == hidden.size() && !full;
}

static void makeParents(const std::string &path) {
  for (size_t at = 0; (at = path.find('/', at + 1)) != std::string::npos;)
    mkdir(real(path.substr(0, at)).c_str(), 0755);
}

bool write(const std::string &path, const std::string &data) {
  if (sim::failing) return false;
  makeParents(path);
  const std::string temporary = real(path) + ".tmp";
  FILE *f = fopen(temporary.c_str(), "wb");
  if (!f) return false;
  const bool ok = put(f, 0, data);
  if (fclose(f) != 0 || !ok) {
    if (!sim::failing) ::remove(temporary.c_str());
    return false;
  }
  // As FAT does: the old file disappears first.
  if (!sector()) return false;
  ::remove(real(path).c_str());
  return sector() && rename(temporary.c_str(), real(path).c_str()) == 0;
}

bool writeAt(const std::string &path, uint32_t offset, const std::string &data) {
  if (sim::failing) return false;
  if (!offset) makeParents(path);
  FILE *f = fopen(real(path).c_str(), "r+b");
  if (!f && !offset) f = fopen(real(path).c_str(), "w+b");
  if (!f) return false;
  struct stat st;
  const bool ok = fstat(fileno(f), &st) == 0 && offset <= st.st_size && put(f, offset, data);
  return fclose(f) == 0 && ok;
}

bool remove(const std::string &path) {
  if (sim::failing) return false;
  ::remove((real(path) + ".tmp").c_str());
  return ::remove(real(path).c_str()) == 0;
}

}  // namespace storage
