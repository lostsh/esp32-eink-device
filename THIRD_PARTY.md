# Third-party components

The code of this project is under the [GNU GPL, version 3 or later](LICENSE). These components keep their own license.

## In this repository

| Component | License | Origin and changes |
|---|---|---|
| `lib/epdiy` | [LGPL-3.0](lib/epdiy/LICENSE) | [epdiy](https://github.com/vroland/epdiy), from the copy in the [LilyGo repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO), commit `87436b5c9d0d` |
| `lib/MeshCore` | [MIT](lib/MeshCore/license.txt) | Part of [MeshCore](https://github.com/meshcore-dev/MeshCore), commit in `library.json` |
| `lib/MeshCore/src/ed25519` | [zlib](lib/MeshCore/src/ed25519/license.txt) | Orson Peters |
| `lib/tinfl` | [MIT](lib/tinfl/LICENSE) | Extracted from [miniz](https://github.com/richgel999/miniz) 3.0.2 |
| `src/reader/hyphen_fr.inc` | MIT, in the file | French patterns of [hyph-utf8](https://github.com/hyphenation/tex-hyphen) |
| `src/reader/fonts` | [OFL-1.1](src/reader/fonts/OFL.txt) | Noto Serif |
| `src/ui/fonts` | [OFL-1.1, icons CC BY 4.0](src/ui/fonts/OFL.txt) | Montserrat, Font Awesome Free 5 |
| `data/ca_bundle.bin` | [MPL-2.0](data/LICENSE.MPL-2.0) | Mozilla's certificate authorities, from the Debian package `ca-certificates` 20250419 |
| `sim/fixtures/certfr.xml` | [Licence Ouverte 2.0](https://www.etalab.gouv.fr/licence-ouverte-open-licence/) | CERT-FR (ANSSI), December 2026 |
| `sim/fixtures/exploited.json` | Public domain (CISA KEV) | Served by [CIRCL](https://vulnerability.circl.lu) |
| `sim/fixtures/weather.json`, `place.json` | [CC BY 4.0](https://open-meteo.com/en/licence) | Open-Meteo, with places by GeoNames |

Changes made in `lib/` are marked `esp32-eink-device` in the sources.

## Downloaded by PlatformIO

LVGL, ArduinoJson, RadioLib, SensorLib, XPowersLib and Crypto are MIT. The Arduino core for ESP32 is LGPL-2.1,
and ESP-IDF is Apache-2.0.

## Sharing a binary

If you share a binary, share the matching source code too. The GPL asks for it, and so do the licenses of epdiy and the
Arduino core, which are linked into the firmware.
