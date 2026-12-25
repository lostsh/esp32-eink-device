#pragma once
#include "app.h"

namespace app_manager {

void begin();
// À appeler en boucle depuis la tâche qui possède LVGL.
void update();
// Le changement est appliqué au prochain update() : appelable depuis un événement LVGL.
void open(const AppInfo &app);
void goHome();
// L'app au premier plan a un travail en cours, ou un changement d'app est demandé.
bool busy();

}  // namespace app_manager
