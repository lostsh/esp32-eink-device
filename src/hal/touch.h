#pragma once

namespace touch {

// Détecte le contrôleur monté sur ce lot (GT911) et le branche sur LVGL.
// Renvoie son nom, ou nullptr si aucun ne répond.
const char *begin();
bool homePressed();
// Avant une veille profonde ou une coupure. Seul un redémarrage réveille le contrôleur.
void sleep();

}  // namespace touch
