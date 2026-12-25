#pragma once
// Dalle e-ink. Aucun type Arduino : le simulateur en fournit une version factice (sim/display_sim.cpp).

namespace display {

bool begin();
// Prochain rafraîchissement : transition soignée (changement d'écran).
void requestQuality();
// Prochain rafraîchissement : effacement complet de la dalle.
void requestClean();
// Prochain rafraîchissement : page de livre tournée. Transition rapide et sans éclat, avec un passage
// soigné toutes les quelques pages à la place du nettoyage complet des autres écrans.
void requestPageTurn();
void setVcom(int millivolts);

}  // namespace display
