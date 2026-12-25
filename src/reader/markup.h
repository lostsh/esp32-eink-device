#pragma once
// Lecteur XML/HTML tolérant, au fil de l'eau et à mémoire bornée. Il ne construit pas d'arbre et ne
// vérifie pas l'imbrication : un livre mal formé se lit quand même.
#include "text.h"

namespace reader {

class Tag {
 public:
  Tag(const std::string &name, const std::string &raw) : name(name), raw_(raw) {}
  bool is(const char *other) const { return name == other; }
  // Valeur avec entités décodées, vide si l'attribut est absent.
  std::string attribute(const char *key) const;

  const std::string &name;  // en minuscules, sans préfixe d'espace de noms

 private:
  const std::string &raw_;
};

class Markup {
 public:
  class Handler {
   public:
    virtual ~Handler() = default;
    virtual void onOpen(const Tag &tag) = 0;
    virtual void onClose(const std::string &name) = 0;
    virtual void onText(uint32_t cp) = 0;
  };

  explicit Markup(Handler &handler) : handler_(handler) {}
  void feed(const char *data, size_t size);
  void finish();

 private:
  enum State : uint8_t { Text, Entity, TagStart, InTag, Bang, Comment, Cdata, Declaration, Instruction, Raw };
  void step(char c);
  void text(char c);
  void emit(uint32_t cp);
  void flushEntity(bool complete);
  void endTag();

  Handler &handler_;
  Decoder decoder_;
  State state_ = Text;
  std::string token_;     // balise, entité ou début de déclaration en cours
  std::string rawName_;   // élément dont le contenu est ignoré : script ou style
  char quote_ = 0, last_ = 0;
  bool overflow_ = false;
  int depth_ = 0;         // crochets d'un DOCTYPE, ou caractères de fin déjà reconnus
};

}  // namespace reader
