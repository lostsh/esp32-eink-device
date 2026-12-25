#pragma once
// Archive ZIP lue par blocs. Le répertoire est chargé une fois, puis chaque entrée est un flux.
#include <memory>
#include <vector>

#include "hal/storage.h"

namespace reader {

// Flux d'octets lu une seule fois. Un appel coûte au plus un bloc lu et 32 Ko décompressés.
class Source {
 public:
  virtual ~Source() = default;
  virtual size_t read(char *out, size_t size) = 0;  // 0 : fin ou erreur
  virtual bool failed() const = 0;
};

// Partie d'un fichier. Partage le fichier avec d'autres flux, d'où le repositionnement.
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
    uint64_t name;  // hash(chemin, sans casse)
    uint32_t header, packed, size, crc;
    uint8_t method;
    bool encrypted;
  };

  explicit Zip(std::shared_ptr<storage::File> file) : file_(std::move(file)) {}
  // Avance la lecture du répertoire ; faux quand c'est fini, voir ok().
  bool step();
  bool ok() const { return stage_ == Ready; }

  const std::vector<Entry> &entries() const { return entries_; }
  int find(const std::string &path) const;  // -1 si absente
  std::unique_ptr<Source> open(int entry) const;  // nullptr si illisible

 private:
  enum Stage { FindEnd, ReadDirectory, Ready, Failed };
  bool findEnd();
  bool readDirectory();

  std::shared_ptr<storage::File> file_;
  std::vector<Entry> entries_;
  std::vector<uint8_t> buffer_;
  Stage stage_ = FindEnd;
  uint32_t scanned_ = 0;            // octets de fin de fichier déjà cherchés
  uint32_t at_ = 0, left_ = 0;      // reste du répertoire
  uint32_t count_ = 0;
};

}  // namespace reader
