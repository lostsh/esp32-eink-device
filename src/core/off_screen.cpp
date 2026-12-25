#include "off_screen.h"

#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

#include "hal/hal.h"
#include "hal/power.h"
#include "hal/storage.h"
#include "ui/ui.h"

static constexpr int kWidth = 540, kHeight = 960;
static constexpr int kPalette = 64;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

// Convertit le BMP vers le format de l'image intégrée. À libérer par free().
static uint8_t *loadCustom() {
  const std::unique_ptr<storage::File> file = storage::open("/extinction.bmp");
  uint8_t header[54];
  if (!file || file->read(header, sizeof header) != sizeof header || header[0] != 'B' || header[1] != 'M') return nullptr;
  const int32_t height = static_cast<int32_t>(le32(header + 22));
  if (le32(header + 18) != kWidth || (height != kHeight && height != -kHeight)) return nullptr;
  if ((header[28] | header[29] << 8) != 24 || le32(header + 30) != 0) return nullptr;
  if (!file->seek(le32(header + 10))) return nullptr;

  auto *out = static_cast<uint8_t *>(malloc(power::kOffImageSize));
  if (!out) return nullptr;
  memcpy(out, power::offImage(0), kPalette);  // 16 gris, du noir au blanc
  uint8_t line[kWidth * 3];                  // 1620 octets : déjà un multiple de 4, donc sans remplissage
  for (int i = 0; i < kHeight; i++) {
    if (file->read(line, sizeof line) != sizeof line) {
      free(out);
      return nullptr;
    }
    const int y = height > 0 ? kHeight - 1 - i : i;  // un BMP commence d'ordinaire par le bas
    uint8_t *to = out + kPalette + y * (kWidth / 2);
    for (int x = 0; x < kWidth; x += 2) {
      const auto level = [&](int at) {
        const uint8_t *bgr = line + at * 3;
        return ((bgr[0] * 29 + bgr[1] * 150 + bgr[2] * 77) / 256 + 8) / 17;
      };
      to[x / 2] = level(x) << 4 | level(x + 1);
    }
  }
  return out;
}

void showOffScreen(const char *note) {
  uint8_t *custom = loadCustom();
  lv_img_dsc_t image = {};
  image.header.cf = LV_IMG_CF_INDEXED_4BIT;
  image.header.w = kWidth;
  image.header.h = kHeight;
  image.data_size = power::kOffImageSize;
  image.data = custom ? custom : power::offImage(power::offImageChoice());

  lv_obj_t *screen = lv_scr_act();
  lv_obj_clean(screen);
  lv_obj_t *picture = lv_img_create(screen);
  lv_img_set_src(picture, &image);
  if (note && *note) {
    lv_obj_t *banner = ui::box(screen);
    lv_obj_set_size(banner, lv_pct(100), 64);
    lv_obj_align(banner, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(banner, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0);
    lv_obj_center(ui::label(banner, &font_ui_24, note));
  }
  // L'image restera des semaines : dalle nettoyée d'abord, pour ne laisser aucune trace.
  hal::requestCleanRefresh();
  lv_obj_invalidate(screen);
  lv_refr_now(nullptr);
  lv_obj_clean(screen);  // `image` disparaît avec cette fonction ; rien n'est redessiné avant la coupure
  free(custom);
}
