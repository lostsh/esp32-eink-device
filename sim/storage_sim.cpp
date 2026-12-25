// Carte SD du simulateur : le dossier sim/sd/.
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

#include <algorithm>

#include "hal/storage.h"

namespace storage {

static std::string real(const std::string &path) { return "sim/sd" + path; }

class HostFile : public File {
 public:
  HostFile(FILE *f, uint32_t size) : f_(f), size_(size) {}
  ~HostFile() override { fclose(f_); }
  size_t read(void *out, size_t size) override { return fread(out, 1, size, f_); }
  bool seek(uint32_t position) override { return position <= size_ && fseek(f_, position, SEEK_SET) == 0; }
  uint32_t size() const override { return size_; }

 private:
  FILE *f_;
  uint32_t size_;
};

std::unique_ptr<File> open(const std::string &path) {
  struct stat st;
  if (stat(real(path).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return nullptr;
  FILE *f = fopen(real(path).c_str(), "rb");
  if (!f) return nullptr;
  return std::unique_ptr<File>(new HostFile(f, st.st_size));
}

bool list(const std::string &directory, std::vector<Entry> &out) {
  out.clear();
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

bool read(const std::string &path, std::string &out, size_t maxSize) {
  const std::unique_ptr<File> file = open(path);
  if (!file || file->size() > maxSize) return false;
  out.resize(file->size());
  return file->read(&out[0], out.size()) == out.size();
}

bool write(const std::string &path, const std::string &data) {
  for (size_t at = 0; (at = path.find('/', at + 1)) != std::string::npos;) mkdir(real(path.substr(0, at)).c_str(), 0755);
  FILE *f = fopen(real(path).c_str(), "wb");
  if (!f) return false;
  const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  return fclose(f) == 0 && ok;
}

bool remove(const std::string &path) { return ::remove(real(path).c_str()) == 0; }

}  // namespace storage
