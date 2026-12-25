# esp32-eink-device

Multi-app firmware for the LilyGo T5 E-Paper S3 Pro (H752-01, 868 MHz).

## Build

Install PlatformIO with `uv tool install platformio==6.1.19` (again after rebuilding the devcontainer).

```sh
pio run                  # firmware
pio run -e sim -t exec   # interface on PC: checks + captures in sim/out/
```

## Flash

The container cannot see USB. From the host machine (Nix required), with the board plugged in:

```sh
./flash/flash.sh
```

The menu backs up, flashes, restores and shows the board's messages. Caches and temporary files stay in
`flash/.work`, deleted on exit along with the packages added to `/nix/store`.
Backups are kept in `flash/backups/`.

If the board is not detected: hold BOOT, press RST, release BOOT.
Writing at `0x0` also erases the settings (NVS). The factory firmware is in the `firmware/` folder of the
[LilyGo repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO).

## Configure

Copy `config.example.json` to the root of the SD card (FAT32) as `config.json`.
Cards above 32 GB are often sold as exFAT, which the firmware cannot read: reformat them as FAT32.

Options:
- `"vcom_mv": 1560`: VCOM voltage of the panel, shown in the settings of the factory firmware.
- `"contact": "…"`: site or address given to the queried services. CIRCL asks automated clients for it.

The time comes from Wi-Fi at every dashboard update, or from Settings > Set clock. A chip keeps it while the board is off.

`sdcard/documentation.txt` is the user guide: copy it to the SD card to read it on the device, and keep it up to date.

## Power off and on

Settings > Power off, or hold the side button (left, bottom). To turn it back on: hold PWR for two seconds
or plug in USB. If it was turned off with USB plugged in, BOOT or RST turns it back on,
and PWR only ten minutes after unplugging.

Image shown while off or sleeping: `/poweroff.bmp` on the SD card (540x960, 24-bit, uncompressed),
otherwise the one chosen in Settings > Off image. To change one in the firmware:
`uv run --with pillow python scripts/gen_off_image.py photo.jpg data/off_1.bin`. These images are part of the
binary: remove personal ones before sharing it.

## Sleep

On the home screen, a short press of the side button shows the sleep screen; it also comes by itself after 5 minutes
without a touch (15 while reading), except with USB plugged in, or with Settings > Auto sleep off. The touch screen and
the light are off; the GPS recording and the radio go on. The status is updated every hour and when something happens.
Hold the side button for one second to come back where you were.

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

## Hike with the GPS

GPS > Turn on the GPS, outside: a first position takes at least half a minute, and more under trees. It does not work indoors.
Then Track > Start recording. The recording goes on with the app closed; Stop asks for confirmation.
Tracks are GPX files in the `tracks` folder of the SD card, named after the date and time of the start.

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

## Layout

- `src/hal/`: hardware. `hal.h`, `power.h`, `rtc.h` and `storage.h` are the interfaces seen by the apps.
- `src/core/`: app lifecycle. `src/apps/`: one app per file. `src/ui/`: shared components.
- `src/feeds/`: dashboard sources. `src/mesh/`: MeshCore messaging, without hardware.
- `src/gps/`: NMEA decoding and GPX recording, without hardware. `service.h` is what the apps see.
- `src/reader/`: reader engine, without Arduino or LVGL. Fonts and hyphenation are generated by `scripts/`.
- `sim/`: fake hardware to run the interface on PC. `make_books.py` builds the test books. `gps_board.cpp` runs the real
  `src/hal/gps_service.cpp` with a simulated GPS module.
- `lib/epdiy`: copy of the LilyGo repository, with a timeout added in `epd_board_poweron`.

Every access to the SD card or the radio goes through `spi_bus::Lock`, block by block.

## License

GPL-3.0-or-later. The components in `lib/` and the fonts keep their own licenses, next to them.
