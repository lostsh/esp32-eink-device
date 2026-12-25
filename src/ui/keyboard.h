#pragma once
#include <lvgl.h>

#include <string>

namespace ui {

// Saisie en plein écran, clavier AZERTY. L'app la garde dans un unique_ptr, appelle update()
// dans son onUpdate(), et la détruit une fois terminée, ou dans onExit().
class Keyboard {
 public:
  enum class Outcome { Editing, Confirmed, Cancelled };

  // `maxBytes` : longueur maximale en octets UTF-8, comme les limites des protocoles.
  Keyboard(lv_obj_t *parent, const char *title, const char *confirm, std::string text, size_t maxBytes);
  ~Keyboard();
  Keyboard(const Keyboard &) = delete;
  Keyboard &operator=(const Keyboard &) = delete;

  Outcome update();
  const std::string &text() const { return text_; }

 private:
  enum Shift { Lower, Once, Locked };

  static void onDraw(lv_event_t *e);
  static void onTouch(lv_event_t *e);
  int keyAt(const lv_point_t &point) const;
  lv_area_t areaOf(int key) const;
  void type(int key);
  void insert(const char *character);
  void erase();
  void touched();
  void show();

  lv_obj_t *panel_, *keys_, *label_, *count_;
  std::string text_;
  const size_t maxBytes_;
  Outcome outcome_ = Outcome::Editing;
  int page_ = 0;
  Shift shift_ = Lower, shownShift_ = Lower;
  // Dernier contact lu.
  bool down_ = false;
  int key_ = -1;
  lv_point_t point_ = {};
  // Texte ou majuscule modifiés mais pas encore affiché.
  bool stale_ = false;
  uint32_t staleSince_ = 0, typedAt_ = 0, releasedAt_ = 0;
};

}  // namespace ui
