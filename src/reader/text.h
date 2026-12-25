#pragma once
// Briques de texte communes au moteur : UTF-8, entités, chemins internes d'un EPUB.
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace reader {

char lower(char c);
// FNV-1a. `fold` ignore la casse ASCII : les EPUB se trompent souvent de casse dans leurs chemins.
uint64_t hash(const std::string &s, bool fold);

void appendUtf8(std::string &out, uint32_t cp);
// Avance `p` d'un caractère ; le texte doit être de l'UTF-8 produit par appendUtf8().
uint32_t nextUtf8(const char *&p, const char *end);

uint32_t fromWindows1252(uint8_t byte);
// Nom sans « & » ni « ; ». 0 si inconnue.
uint32_t entity(const std::string &name);
// « e » + accent combinant (textes venus de macOS) ; 0 si la paire n'existe pas.
uint32_t compose(uint32_t base, uint32_t mark);

// Résout `href` depuis le dossier du fichier `base` ; l'ancre éventuelle va dans `fragment`.
std::string resolvePath(const std::string &base, const std::string &href, std::string *fragment = nullptr);

// Octets vers caractères. Ce qui n'est pas de l'UTF-8 valide est lu comme du Windows-1252,
// ce qui couvre les vieux fichiers sans avoir à deviner leur encodage.
class Decoder {
 public:
  template <typename F>
  void feed(uint8_t b, F &&out) {
    if (need_) {
      if ((b & 0xC0) == 0x80) {
        pending_[count_++] = b;
        if (count_ < need_) return;
        const uint32_t cp = value();
        if (!cp) return flush(out);
        need_ = 0;
        return out(cp);
      }
      flush(out);
    }
    if (b < 0x80) return out(b);
    if (b < 0xC2 || b > 0xF4) return out(fromWindows1252(b));
    pending_[0] = b;
    count_ = 1;
    need_ = b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
  }
  template <typename F>
  void flush(F &&out) {
    const int n = need_ ? count_ : 0;
    need_ = 0;
    for (int i = 0; i < n; i++) out(fromWindows1252(pending_[i]));
  }

 private:
  uint32_t value() const;  // 0 si la séquence est invalide
  uint8_t pending_[4];
  int count_ = 0, need_ = 0;
};

}  // namespace reader
