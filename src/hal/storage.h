#pragma once
// Carte SD vue par le reste du code. Aucun type Arduino : le simulateur en fournit une
// version sur le dossier sim/sd/. Chaque appel prend et relâche lui-même spi_bus::Lock.
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

namespace storage {

struct Entry {
  std::string name;  // sans le chemin
  uint32_t size;
  bool directory;
};

class File {
 public:
  virtual ~File() = default;
  // Renvoie le nombre d'octets lus, inférieur à `size` en fin de fichier ou sur erreur.
  virtual size_t read(void *out, size_t size) = 0;
  virtual bool seek(uint32_t position) = 0;
  virtual uint32_t size() const = 0;
};

// Les chemins sont absolus : "/livres/roman.epub".
std::unique_ptr<File> open(const std::string &path);  // lecture seule, nullptr si absent
bool list(const std::string &directory, std::vector<Entry> &out);

// Fichier entier. `write` crée le dossier parent, écrit à côté puis renomme ; `read`
// retrouve le fichier provisoire si une coupure a eu lieu juste avant le renommage.
bool read(const std::string &path, std::string &out, size_t maxSize = 64 * 1024);
bool write(const std::string &path, const std::string &data);
bool remove(const std::string &path);

}  // namespace storage
