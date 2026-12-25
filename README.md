# esp32-eink-device

Firmware multi-apps pour LilyGo T5 E-Paper S3 Pro (H752-01, 868 MHz).

## Compiler

PlatformIO s'installe avec `uv tool install platformio==6.1.19` (à refaire après une reconstruction du devcontainer).

```sh
pio run                  # firmware
pio run -e sim -t exec   # interface sur PC : contrôles + captures dans sim/out/
```

## Flasher

Le conteneur ne voit pas l'USB. Depuis la machine hôte (Nix requis), carte branchée :

```sh
./flash/flash.sh
```

Le menu sauvegarde, flashe, restaure et affiche les messages de la carte. Caches et fichiers
temporaires restent dans `flash/.work`, effacé en quittant avec les paquets ajoutés à `/nix/store`.
Les sauvegardes sont gardées dans `flash/backups/`.

Si la carte n'est pas détectée : maintenir BOOT, appuyer sur RST, relâcher BOOT.
Écrire à `0x0` efface aussi les réglages (NVS). Le firmware d'usine est dans le dossier
`firmware/` du [dépôt LilyGo](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO).

## Configurer

Copier `config.example.json` à la racine de la carte SD (FAT32) sous le nom `config.json`.
Au-delà de 32 Go, les cartes sont souvent vendues en exFAT, que le firmware ne lit pas : reformater en FAT32.

Options :
- `"vcom_mv": 1560` : tension VCOM propre à la dalle, visible dans les réglages du firmware d'usine.
- `"contact": "…"` : site ou adresse transmis aux services interrogés. CIRCL le demande aux clients automatiques.

L'heure vient du Wi-Fi à chaque mise à jour du dashboard, ou de Réglages > Régler l'heure. Une puce la conserve carte éteinte.

## Éteindre et rallumer

Réglages > Éteindre, ou appui long sur le bouton latéral (à gauche, en bas). Pour rallumer : maintenir PWR deux secondes
ou brancher l'USB. Éteinte avec l'USB branché, la carte se rallume par BOOT ou RST,
et par PWR seulement dix minutes après avoir été débranchée.

Image affichée une fois éteinte : `/extinction.bmp` sur la carte SD (540x960, 24 bits, non compressé),
sinon celle choisie dans Réglages > Image d'arrêt. Pour en changer une dans le firmware :
`uv run --with pillow python scripts/gen_off_image.py photo.jpg data/off_1.bin`. Ces images sont dans le
binaire : les retirer avant de le partager, si elles sont personnelles.

## Autonomie

Le GPS L76K, inutilisé, ne sait pas dormir et partage l'alimentation de la radio. Sans besoin de MeshCore :
Réglages > Radio, pour couper les deux. Ils se rallument brièvement pendant les accès à la carte SD.

## Lire

Copier des `.epub` (sans DRM) ou des `.txt` dans un dossier `livres` de la carte SD, ou à sa racine.
Toucher à droite : page suivante ; à gauche : page précédente ; au centre : menu.
La position et la taille du texte sont gardées par livre dans `/cache/liseuse.txt`. Les images ne sont pas affichées.

## MeshCore

Émission interdite tant qu'elle n'est pas acceptée dans l'app : visser l'antenne 868 MHz avant. Préréglage « EU/UK (Narrow) »,
10 % de temps d'émission par heure au plus. L'identité est dans la mémoire interne, donc aussi dans `flash/backups/` :
ne pas partager ces fichiers.

## Organisation

- `src/hal/` : matériel. `hal.h` est la seule interface vue par les apps.
- `src/core/` : cycle de vie des apps. `src/apps/` : une app par fichier. `src/ui/` : composants communs.
- `src/reader/` : moteur de la liseuse, sans Arduino ni LVGL. Polices et césures sont générées par `scripts/`.
- `sim/` : matériel factice pour exécuter l'interface sur PC. `make_books.py` y fabrique les livres de test.
- `lib/epdiy` : copie du dépôt LilyGo, avec un délai maximal ajouté dans `epd_board_poweron`.

Tout accès à la SD ou à la radio se fait sous `spi_bus::Lock`, bloc par bloc.

## License

GPL-3.0-or-later. The components in `lib/` and the fonts keep their own licenses, next to them.
