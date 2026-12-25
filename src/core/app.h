#pragma once
#include <lvgl.h>

// Une app n'existe qu'au premier plan : elle est construite à l'ouverture et
// détruite à la fermeture, donc toute sa mémoire revient au launcher.
// Ce qui doit survivre (radio, stockage) vit dans hal/, pas dans une app.
class App {
 public:
  virtual ~App() = default;
  // `root` est la zone sous la barre de titre. LVGL la détruit après onExit().
  virtual void onInit(lv_obj_t *root) = 0;
  virtual void onUpdate() {}
  virtual void onExit() {}
};

struct AppInfo {
  const char *title;
  const char *icon;   // glyphe de font_icons_96
  App *(*create)();   // nullptr : pas encore développée
};
