#pragma once
#include <lvgl.h>

namespace ui {

void styleScreen(lv_obj_t *screen);
// Barre de titre (retour, heure, titre, batterie) ; renvoie la zone de contenu.
lv_obj_t *buildFrame(lv_obj_t *screen, const char *title, bool backButton);
// Tout l'écran, sans barre de titre.
lv_obj_t *buildFullScreen(lv_obj_t *screen);
// Actualise la batterie de la barre, au plus une fois par minute, et l'heure.
void updateFrame();

// Conteneur transparent, sans bordure ni défilement.
lv_obj_t *box(lv_obj_t *parent);
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, const char *text);
lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t onClick, void *user = nullptr);
// Ne redessine que si le texte change : chaque invalidation coûte un rafraîchissement.
void setText(lv_obj_t *label, const char *text);

}  // namespace ui
