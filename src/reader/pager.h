#pragma once
// Navigation dans un livre ouvert. Tout le travail est découpé en étapes courtes : la page demandée
// d'abord, puis la suivante et la précédente, prêtes avant que le lecteur ne tourne la page.
#include "book.h"
#include "layout.h"

namespace reader {

class Pager {
 public:
  Pager(const Book &book, const Metrics &metrics);

  void goTo(size_t chapter, uint32_t position);
  void goToEntry(size_t tocIndex);
  // À appeler après un changement des mesures : garde l'endroit du texte.
  void relayout();
  // Tourne tout de suite si la page est prête, sinon dès qu'elle le sera.
  void turn(int direction);

  // Fait avancer le travail d'une étape. Faux quand il n'y a plus rien à préparer.
  bool step();
  // Page à afficher ; nullptr tant que la première n'est pas prête.
  const Page *page() const { return current_.state == Slot::Ready ? &current_.page : nullptr; }
  uint32_t revision() const { return revision_; }  // change avec la page
  bool waiting() const { return wanted_ != 0 || current_.state == Slot::Pending; }
  bool atEnd() const { return current_.state == Slot::Ready && next_.state == Slot::None; }
  bool failed() const { return failed_; }

 private:
  struct Slot {
    enum State { Pending, Ready, None } state = None;  // None : il n'y a pas de telle page
    enum Mode { From, Before, End, Entry } mode = From;
    size_t chapter = 0;
    uint32_t at = 0;       // position (From, Before) ou entrée de la table (Entry)
    int direction = 1;     // où continuer si le chapitre est vide
    Page page;
  };

  static Slot request(Slot::Mode mode, size_t chapter, uint32_t at, int direction);
  Slot after(const Page &page) const;
  Slot before(const Page &page) const;
  void prepareNeighbours();
  void applyTurn();
  bool resolve(Slot &slot);  // vrai s'il reste du travail
  Chapter &chapter(size_t index);
  void describe(const Chapter &chapter, Page &page) const;

  const Book &book_;
  Layout layout_;
  Slot current_, next_, previous_;
  struct Cached {
    size_t index = 0;
    std::unique_ptr<Chapter> chapter;
  } cache_[2];
  int wanted_ = 0;
  uint32_t revision_ = 0;
  bool failed_ = false;
};

}  // namespace reader
