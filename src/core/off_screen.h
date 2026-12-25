#pragma once

// Affiche l'image d'extinction en plein écran : /extinction.bmp de la carte SD si elle
// convient (540x960, 24 bits, non compressée), sinon celle du firmware.
// `note` : court texte ajouté en bas, ou nullptr.
void showOffScreen(const char *note);
