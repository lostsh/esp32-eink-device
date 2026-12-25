#pragma once
// Livres présents sur la carte et progression de lecture, gardée dans /cache/liseuse.txt.
#include <stdint.h>

#include <string>
#include <vector>

namespace reader {

struct Progress {
  std::string path;
  uint32_t fileSize = 0;  // si le fichier change, la position ne veut plus rien dire
  uint16_t chapter = 0;
  uint32_t position = 0;  // dans le texte du chapitre, indépendante de la taille de police
  int size = 1;           // taille de police, 0 à 2
  int percent = 0;
  std::string title, author;
};

struct ShelfItem {
  std::string path;
  const Progress *progress;  // nullptr si le livre n'a jamais été ouvert
  std::string title, detail;
};

class Shelf {
 public:
  void load();
  // Livres de /livres puis de la racine : en cours d'abord (le plus récent en tête), puis par titre.
  // Les pointeurs valent jusqu'au prochain remember().
  std::vector<ShelfItem> books() const;
  // Progression connue, sinon une nouvelle avec la dernière taille choisie.
  Progress find(const std::string &path, uint32_t fileSize) const;
  // Place ce livre en tête et écrit sur la carte. Faux si l'écriture échoue.
  bool remember(const Progress &progress);

 private:
  std::vector<Progress> entries_;  // du plus récent au plus ancien
};

}  // namespace reader
