#pragma once
// Mise en page : du texte d'un chapitre à une page de mots placés au pixel.
#include "chapter.h"

namespace reader {

enum Face : uint8_t { Regular, Italic, Bold, Heading, FaceCount };

// Mesures fournies par l'app à partir de ses polices.
class Metrics {
 public:
  virtual ~Metrics() = default;
  // Chasse en pixels, crénage avec `next` compris (0 s'il n'y en a pas).
  virtual int advance(Face face, uint32_t cp, uint32_t next) const = 0;
  int width = 0, height = 0;              // zone de texte
  int em = 0;                             // corps du texte courant
  int lineHeight = 0, baseline = 0;       // texte courant ; baseline depuis le haut de la ligne
  int titleHeight = 0, titleBaseline = 0;
};

struct Run {
  int16_t x, y;  // y : ligne de base
  Face face;
  uint16_t at, size;  // dans Page::text
};

struct Page {
  uint16_t chapter = 0;
  uint32_t start = 0, end = 0;  // positions dans le texte du chapitre
  bool last = false;            // dernière du chapitre
  int percent = 0;
  int toc = -1;                 // entrée de la table des matières en cours
  std::string text;
  std::vector<Run> runs;
};

class Layout {
 public:
  explicit Layout(const Metrics &metrics) : m_(metrics) {}
  void setFrench(bool french) { french_ = french; }

  // Texte à avoir en mémoire autour d'une position pour mettre en page à partir d'elle, ou jusqu'à elle.
  static constexpr uint32_t kReach = 3 * kMaxParagraph;

  // Page commençant à la ligne qui contient `start`. Remplit start, end, text et runs.
  void build(const TextStore &text, uint32_t start, Page &page);
  // Début de la page qui se termine juste avant `end`.
  uint32_t startBefore(const TextStore &text, uint32_t end);

 private:
  struct Glyph {
    uint32_t cp : 24;
    uint32_t face : 8;
    uint16_t at;  // dans le paragraphe
    uint8_t width;
  };
  struct Line {
    size_t from, to, next;  // `next` : premier caractère de la ligne suivante
    int x, width;           // place disponible
    bool hyphen, justify;
  };

  uint32_t paragraphStart(const TextStore &text, uint32_t at);
  bool load(const TextStore &text, uint32_t start);
  void breakLines();
  Line breakLine(size_t from, int x, int width, bool hyphenate);
  size_t hyphenate(size_t from, size_t overflow, int room) const;
  void place(const Line &line, int top, Page &page) const;
  int hyphenWidth(Face face) const { return m_.advance(face, '-', 0); }
  int lineHeight(Kind kind) const { return kind == Title || kind == Subtitle ? m_.titleHeight : m_.lineHeight; }
  int spaceBetween(Kind above, Kind below) const;
  uint32_t offset(size_t glyph) const { return glyph == 0 ? start_ : start_ + glyphs_[glyph].at; }

  const Metrics &m_;
  bool french_ = true;

  // Paragraphe chargé.
  uint32_t start_ = 0, end_ = 0;
  Kind kind_ = Body;
  std::string raw_;
  std::vector<Glyph> glyphs_;
  std::vector<Line> lines_;
};

}  // namespace reader
