#pragma once

namespace display {

bool begin();
// Prochain rafraîchissement : transition soignée (changement d'écran).
void requestQuality();
// Prochain rafraîchissement : effacement complet de la dalle.
void requestClean();
void setVcom(int millivolts);

}  // namespace display
