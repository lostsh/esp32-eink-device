#pragma once
// Un chapitre converti au fil de l'eau en texte simple balisé, gardé dans une fenêtre bornée.
//
// Format : une suite de paragraphes [genre][contenu UTF-8]['\n']. Une position dans ce texte
// désigne un endroit du livre quelle que soit la taille de police : c'est elle qui est mémorisée.
#include <memory>
#include <vector>

#include "markup.h"
#include "zip.h"

namespace reader {

enum Kind : char {
  Body = 0x10,
  BodyAfterGap,  // précédé d'un blanc voulu par l'auteur
  Continuation,  // suite d'un paragraphe trop long pour être traité d'un coup
  Title,
  Subtitle,
  ListItem,
  ListText,
  Quote,
  Separator,
};
enum Code : char { ItalicOn = 2, ItalicOff, BoldOn, BoldOff, LineBreak = 0x0B };

// Taille maximale d'un paragraphe, genre et '\n' compris.
static constexpr uint32_t kMaxParagraph = 8192;

// Texte par morceaux : ajouter ne recopie jamais l'existant et les plus anciens sont recyclés.
class TextStore {
 public:
  TextStore() = default;
  ~TextStore() { clear(); }
  TextStore(const TextStore &) = delete;
  TextStore &operator=(const TextStore &) = delete;

  bool append(const char *data, size_t size);  // faux si la mémoire manque
  void clear();
  uint32_t begin() const { return dropped_; }
  uint32_t end() const { return end_; }
  // Copie [at, at + size[, limité à ce qui est disponible.
  size_t read(uint32_t at, char *out, size_t size) const;

 private:
  std::vector<char *> chunks_;
  uint32_t dropped_ = 0, end_ = 0;
};

// Met en paragraphes un flux de caractères et d'indications de structure.
class TextBuilder {
 public:
  explicit TextBuilder(TextStore &store) : store_(store) { text_.reserve(kMaxParagraph + 16); }

  void put(uint32_t cp);
  void lineBreak();
  void endParagraph();
  void gap() { gap_ = true; }
  void setKind(Kind kind) { kind_ = kind; }
  void setMarker(const std::string &marker) { marker_ = marker; }
  void setStyle(bool italic, bool bold) { italic_ = italic, bold_ = bold; }
  // Position du paragraphe en cours, ou du prochain.
  uint32_t position() const { return store_.end(); }
  bool failed() const { return failed_; }

 private:
  void visible(uint32_t cp);
  void commit(Kind kind, const std::string &content);
  bool makeSeparator();

  TextStore &store_;
  std::string text_;
  std::string marker_;       // puce ou numéro, écrit avec le premier caractère
  Kind kind_ = Body;
  uint32_t last_ = 0;        // dernier caractère écrit, pour les accents combinants
  size_t lastAt_ = 0;
  bool italic_ = false, bold_ = false, italicOn_ = false, boldOn_ = false;
  bool space_ = false, content_ = false, blank_ = false, gap_ = false, continued_ = false, failed_ = false;
};

class Chapter {
 public:
  enum Format { Xhtml, Text, WrappedText };  // WrappedText : lignes coupées à largeur fixe
  struct Anchor {
    uint64_t id;     // hash de l'attribut id
    uint32_t index;  // numéro d'entrée dans la table des matières
  };
  struct Mark {
    uint32_t index, at;
  };

  // `sourceSize` : taille annoncée, pour situer une position dans le chapitre.
  Chapter(std::unique_ptr<Source> source, uint32_t sourceSize, Format format, std::vector<Anchor> anchors);
  ~Chapter();

  // Convertit un bloc. Faux quand le chapitre est terminé.
  bool pump();
  bool done() const { return done_; }
  bool failed() const { return failed_; }
  const TextStore &text() const { return store_; }
  // Fraction du chapitre située avant `at`, de 0 à 1.
  float fraction(uint32_t at) const;
  const std::vector<Mark> &marks() const { return marks_; }  // ancres rencontrées

 private:
  class Converter;
  class XhtmlConverter;
  class PlainConverter;

  std::unique_ptr<Source> source_;
  TextStore store_;
  TextBuilder builder_{store_};
  std::vector<Mark> marks_;
  std::unique_ptr<Converter> converter_;
  std::vector<std::pair<uint32_t, uint32_t>> progress_;  // (position, octets source lus)
  uint32_t sourceSize_, consumed_ = 0;
  bool done_ = false, failed_ = false;
};

}  // namespace reader
