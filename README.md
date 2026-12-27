# esp32-eink-device

Firmware for the **LilyGo T5 E-Paper S3 Pro** (H752-01): a pocket e-paper device to read, hike, and send messages
without a phone or a network.

| Home | Hike | Track | Sleep |
|---|---|---|---|
| ![Home screen, with a track being recorded](docs/screenshots/home.png) | ![Offline map with a route, the distance left and the sunset](docs/screenshots/hike.png) | ![Track being recorded](docs/screenshots/gps.png) | ![Sleep screen](docs/screenshots/sleep.png) |

| Reader | Messages | Dashboard | Article |
|---|---|---|---|
| ![A page of a book](docs/screenshots/reader.png) | ![A MeshCore conversation](docs/screenshots/mesh.png) | ![Weather and news](docs/screenshots/dashboard.png) | ![An article read offline](docs/screenshots/article.png) |

These pictures come from the simulator. Map: © IGN, © OpenStreetMap contributors.

- **GPS**: offline maps, routes to follow, GPX recording, long hikes with a point every 2 to 30 minutes.
- **Messages**: [MeshCore](https://github.com/meshcore-dev/MeshCore) over LoRa, private and in channels.
- **Reader**: EPUB and TXT, with French hyphenation.
- **Dashboard**: weather and security news, over Wi-Fi. The articles stay on the SD card, to read without a network.
- **Sleep and power off**: a picture and the state of the device, touch screen off.

The [user guide](sdcard/documentation.txt) explains every screen. Two longer texts explain what is behind it: the
[radio](sdcard/lora.txt) (LoRa, range, the law in France, MeshCore) and the [GPS](sdcard/gps.txt). Copy them to the `books`
folder of the SD card to read them on the device.

> [!WARNING]
> A personal project, tested on one device. It is not an emergency beacon: do not rely on it for your safety.
> The firmware comes without warranty. Back up the factory firmware before the first installation.

## Hardware

Only the H752-01 with the GT911 touch controller and the L76K GPS is supported. The radio is set for Europe, 868 MHz band.
Other batches may have another touch controller: the screen would then not respond to touch.

Made in France: the time zone is Europe/Paris (`kTimezone` in `src/hal/rtc.h`), the on-screen keyboard is AZERTY, and
part of the news is in French.

## Build

With [PlatformIO](https://platformio.org) 6.1, for example `uv tool install platformio==6.1.19`:

```sh
pio run                          # firmware

python3 sim/make_books.py        # once: test books for the simulator
pio run -e sim -t exec           # interface on a PC: checks, and one picture per screen in sim/out/
```

The first build downloads the compilers and the libraries, about 550 MB (2 GB once installed). The next ones need no network.

## Flash

Hold BOOT, press RST and release BOOT if the board is not detected.

```sh
uv tool install esptool

# Back up the factory firmware first. It takes a few minutes.
mkdir -p flash/backups
esptool --chip esp32s3 read_flash 0 0x1000000 flash/backups/factory.bin

pio run -t upload                # installs or updates, and keeps the settings
```

To restore a backup: `esptool --chip esp32s3 write_flash 0x0 flash/backups/factory.bin`. The same command writes
`.pio/build/t5s3-pro/firmware-merged.bin`, a complete image: both erase the settings.
The factory firmware is in the `firmware/` folder of the
[LilyGo repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO).

With Nix, `./flash/flash.sh` does the same from a menu, once the firmware is built, and removes what it downloaded when
it exits.
Do not share a backup: it contains the settings and the private key of MeshCore.

## Configure

Copy `config.example.json` to the root of the SD card (FAT32) as `config.json`.
Cards above 32 GB are often sold as exFAT, which the firmware cannot read: reformat them as FAT32.

Options:
- `"vcom_mv": 1560`: VCOM voltage of the panel, shown in the settings of the factory firmware.
- `"contact": "…"`: site or address given to the queried services. CIRCL asks automated clients for it.

The time comes from Wi-Fi at every dashboard update, or from Settings > Set clock. A chip keeps it while the board is off.

## Power off and on

Settings > Power off, or hold the side button (left, bottom). To turn it back on: hold PWR for two seconds
or plug in USB. If it was turned off with USB plugged in, BOOT or RST turns it back on,
and PWR only ten minutes after unplugging.

## Your own pictures

`/poweroff.bmp` on the SD card (540x960, 24-bit, uncompressed) replaces the picture shown while off or sleeping.
Otherwise it is one of the four in the firmware, chosen in Settings > Off image. To replace those four without changing
the repository:

1. Convert your pictures, to `off_0.bin` up to `off_3.bin` in a folder outside the repository:
   `uv run --with pillow python scripts/gen_off_image.py photo.jpg ../pictures/off_0.bin`
2. Create `platformio.local.ini`, which Git ignores:
   ```ini
   [off_images]
   dir = ../pictures
   ```
3. Run `pio run -t clean`, then `pio run`. Do not share this binary: it contains your pictures.

## Sleep

On the home screen, a short press of the side button shows the sleep screen; it also comes by itself after 5 minutes
without a touch (15 while reading), except with USB plugged in, or with Settings > Auto sleep off. The touch screen and
the light are off; the GPS recording and the radio go on. The status is updated every hour and when something happens.
Hold the side button for one second to come back to the app you left. A MeshCore message being typed is kept as a draft.

## Battery life

The L76K GPS cannot sleep and shares the radio's power supply, which is only cut when both are off: turn off the
radio in Settings > Radio if you do not need MeshCore, and the GPS in its own app. The supply comes back on briefly
during SD card access.

## Read

Copy `.epub` (without DRM) or `.txt` files to a `books` folder on the SD card, or to its root.
Tap right: next page; left: previous page; center: menu.
Position and text size are kept per book in `/cache/reader.txt`. Images are not shown.

## MeshCore

Transmission is blocked until accepted in the app. The 868 MHz antenna is inside the case: if you ever open it,
check that it is still connected, transmitting without it can damage the radio. "EU/UK (Narrow)" preset, 10% airtime per hour at most. The identity is in the internal memory, hence also in `flash/backups/`:
do not share those files.

Three tabs: Messages, Nodes (every device heard, with a link test) and Status (reception, airtime, settings). MeshCore
has no "online" status: the app only shows when a device was last heard. "Repeated by 2" means that two repeaters were
heard passing your message on. In France, Status > Settings > Region adds the "#fr" region, which the repeaters must know.

## Hike with the GPS

GPS > Turn on the GPS, outside: a first position takes at least half a minute, and more under trees. It does not work indoors.
Then Track > Start recording. The recording goes on with the app closed; Stop asks for confirmation.
Tracks are GPX files in the `tracks` folder of the SD card, named after the date and time of the start.
After a restart or a crash, the recording goes on by itself in the same file.

Hike tab: an offline map with your position, the route and the track. Copy maps (`.mbtiles`, made with
[tools/make_map.py](tools/README.md)) into `/maps` and routes (`.gpx`, from any site) into `/routes`, then choose them on the Hike tab, or later in
Menu. It shows the distance and ascent left, the arrival time at your own pace, the sunset, and the latest time to turn
back. Sunset is computed for a flat horizon: in a valley, the light goes earlier. Without a map, the route is drawn on white.

Long hike: Track > Recording mode saves a point every 2, 5, 10 or 30 minutes; the GPS and the board sleep in between.
After a minute without a touch, the touch screen sleeps too: the side button wakes it.
The track is made of straight lines, so its distance is shorter than the real one. Turn off the radio first
(Settings > Radio): otherwise the GPS stays powered and little battery is saved.

Battery life, radio off and screen rarely used. These are estimates, computed and not measured:

| Recording mode | Estimate |
|---|---|
| continuous | 17 to 25 h |
| every 2 min | about 2 days |
| every 5 min | about 3 days |
| every 10 min | about 4 days |
| every 30 min | just under 5 days: sleep itself then uses most of the battery |

GPS > Time compares the satellite time with the device time; only its button sets the clock. Not possible during a long hike.
"Send my position" writes the coordinates to a MeshCore conversation, after showing the exact text: on a channel, everyone can read it.

## Privacy

- The device has no account and sends no statistics. Over Wi-Fi, it only contacts Open-Meteo (with the name of your city),
  CERT-FR, CIRCL, Lobsters, LinuxFr and a time server.
- The GPS transmits nothing. Your position only leaves with "Send my position".
- MeshCore encrypts private messages, but without forward secrecy and with a short authentication code of 2 bytes. Channels
  are public, and so are the name and the key in your announcements. See chapters 14 and 19 of the [guide](sdcard/lora.txt).
- Nothing is encrypted on the device: messages, keys, tracks and the Wi-Fi password can be read by whoever has it.
- On the computer, `tools/make_map.py` asks public servers for the map: they see the area you choose.

## Layout

- `src/hal/`: hardware. `hal.h`, `power.h`, `rtc.h` and `storage.h` are the interfaces seen by the apps.
- `src/core/`: app lifecycle. `src/apps/`: one app per file. `src/ui/`: shared components.
- `src/feeds/`: dashboard sources. `src/mesh/`: MeshCore messaging, without hardware.
- `src/gps/`: NMEA decoding and GPX recording, without hardware. `service.h` is what the apps see.
- `src/map/`: offline maps. `src/hike/`: route, progress and times. Both without hardware.
- `src/reader/`: reader engine, without Arduino or LVGL. Fonts and hyphenation are generated by `scripts/`.
- `sim/`: fake hardware to run the interface on PC. `make_books.py` builds the test books. `gps_board.cpp` runs the real
  `src/hal/gps_service.cpp` with a simulated GPS module.
- `lib/`: modified copies of epdiy and MeshCore, and tinfl, see [THIRD_PARTY.md](THIRD_PARTY.md).

Every access to the SD card or the radio goes through `spi_bus::Lock`, block by block.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Copyright (C) 2026 Yohann Vernhes

This program is free software: you can redistribute it and/or modify it under the terms of the
[GNU General Public License](LICENSE), version 3 or any later version. It comes without any warranty.
In short: if you share this firmware or a device that contains it, modified or not, share its source code too.

The components listed in [THIRD_PARTY.md](THIRD_PARTY.md) keep their own licenses.

Additional permission under section 7 of the GNU GPL version 3: you may link or combine this program with the libraries
that Espressif provides for its chips, including those available only in binary form (Wi-Fi, Bluetooth and PHY), and
convey the resulting work.

Weather data by [Open-Meteo](https://open-meteo.com) (CC BY 4.0), places by [GeoNames](https://www.geonames.org).
Not affiliated with LilyGo or MeshCore.
