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
| `sim/fixtures/certfr.xml`, `certfr-alert.json` | [Licence Ouverte 2.0](https://www.etalab.gouv.fr/licence-ouverte-open-licence/) | CERT-FR (ANSSI), December 2026 |
| `sim/fixtures/exploited.json` | Public domain (CISA KEV) | Served by [CIRCL](https://vulnerability.circl.lu) |
| `docs/screenshots/hike.png` | [Licence Ouverte 2.0](https://www.etalab.gouv.fr/licence-ouverte-open-licence/), [ODbL](https://www.openstreetmap.org/copyright) | Map © IGN (Plan IGN), path © OpenStreetMap contributors |
| `sim/fixtures/weather.json`, `place.json` | [CC BY 4.0](https://open-meteo.com/en/licence) | Open-Meteo, with places by GeoNames |

The other files of `sim/fixtures`, and the maps, routes and messages of the simulator, are invented. The test books quote
Flaubert, Hugo and Verne, in the public domain.

Changes made in `lib/` are marked `esp32-eink-device` in the sources.

## Downloaded by PlatformIO

LVGL, ArduinoJson, RadioLib, SensorLib, XPowersLib and Crypto are MIT. The Arduino core for ESP32 is LGPL-2.1, and ESP-IDF
is Apache-2.0.

[SQLite](https://www.sqlite.org) 3.55.0 is in the public domain. It comes from sqlite.org, and the build stops if
`sqlite3.c` is not the expected file (`scripts/sqlite_options.py`). If the address in `platformio.ini` no longer works, put
there the address of any copy of `sqlite-amalgamation-3550000.zip`.

## Formulas

- Sunset: [NOAA solar calculator](https://gml.noaa.gov/grad/solcalc/), after Jean Meeus, "Astronomical Algorithms".
- Walking time: DIN 33466, adjusted to your own pace.

## Maps

This repository contains no map. Those made by `tools/make_map.py` contain data under these licenses, which also apply to
the files you share. The authors are shown under the map, and the full list is in the menu of the Hike tab when no route is
followed.

| Data | License |
|---|---|
| Plan IGN | [Licence Ouverte 2.0](https://www.etalab.gouv.fr/licence-ouverte-open-licence/), © IGN |
| OpenStreetMap | [ODbL](https://www.openstreetmap.org/copyright), © OpenStreetMap contributors |
| Huts of [refuges.info](https://www.refuges.info/wiki/licence/) | [CC BY-SA 2.0](https://creativecommons.org/licenses/by-sa/2.0/) |
| Elevation | [Terrain tiles](https://github.com/tilezen/joerd/blob/master/docs/attribution.md) of Mapzen: Copernicus EU-DEM, SRTM, GMTED2010 |

## Sharing a binary

If you share a binary, share the matching source code too. The GPL asks for it, and so do the licenses of epdiy and the
Arduino core, which are linked into the firmware.
