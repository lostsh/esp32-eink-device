#include "touch.h"

#include <Arduino.h>
#include <TouchDrvGT911.hpp>
#include <Wire.h>
#include <lvgl.h>

#include "pins.h"

namespace touch {

static TouchDrvGT911 gt911;
static bool homeFlag = false;

static bool readGt911(lv_point_t *p) {
  // Le contrôleur publie à peu près au rythme où on le lit : un point manquant n'est
  // un relâchement que s'il dure.
  static constexpr uint32_t kReleaseMs = 60;
  static uint32_t seenAt = 0;
  static bool pressed = false;
  int16_t x, y;
  if (gt911.isPressed() && gt911.getPoint(&x, &y, 1)) {
    p->x = x;
    p->y = y;
    seenAt = millis();
    pressed = true;
  } else if (pressed && millis() - seenAt > kReleaseMs) {
    pressed = false;
  }
  return pressed;
}

static bool (*readPoint)(lv_point_t *) = nullptr;

static void readCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  static lv_point_t last;
  data->state = readPoint(&last) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point = last;
}

const char *begin() {
  const char *name = nullptr;
  gt911.setPins(PIN_TOUCH_RST, PIN_TOUCH_INT);
  if (gt911.begin(Wire, GT911_SLAVE_ADDRESS_L, PIN_I2C_SDA, PIN_I2C_SCL)) {
    gt911.setInterruptMode(LOW_LEVEL_QUERY);
    gt911.setHomeButtonCallback([](void *) { homeFlag = true; }, nullptr);
    readPoint = readGt911;
    name = "GT911";
  }
  if (!name) return nullptr;

  static lv_indev_drv_t drv;
  lv_indev_drv_init(&drv);
  drv.type = LV_INDEV_TYPE_POINTER;
  drv.read_cb = readCb;
  lv_indev_drv_register(&drv);
  return name;
}

bool homePressed() {
  const bool pressed = homeFlag;
  homeFlag = false;
  return pressed;
}

void sleep() {
  if (readPoint == readGt911) gt911.sleep();
  // Maintenu en reset pendant la veille profonde, comme le fait le firmware d'usine.
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  gpio_hold_en(static_cast<gpio_num_t>(PIN_TOUCH_RST));
}

}  // namespace touch
