# Contributing

Issues and pull requests are welcome. Your contribution is published under the license of the project, GPL-3.0-or-later. For a large change, open an issue first.

## Before a pull request

```sh
python3 sim/make_books.py            # once: test books
pio run -e sim && .pio/build/sim/program   # every check must print "ok"
pio run -e t5s3-pro
clang-format -i <changed files>      # version 20
```

The simulator also writes one picture per screen in `sim/out/`: look at those your change affects.
Say in the pull request what you tried on a real board, and what you did not.

## Conventions

- Everything is in English: code, comments, interface, logs. The test books are in French, to check accents and
  hyphenation.
- C++17, `.clang-format` for the layout. `kConstant`, `function()`, `variable`, `member_`.
- Comments explain why, not what.
- Apps only see the interfaces of `hal/`, `map/`, `gps/service.h`, `hike/service.h`, `mesh/service.h` and `feeds/service.h`, never the hardware.
- Every access to the SD card or the radio goes through `spi_bus::Lock`, block by block.
- Each screen refresh costs time and battery: only change a label when its text changes (`ui::setText`).
- New behavior comes with a check in `sim/`.

## Never commit

Backups of a board (`flash/backups/`), `config.json` and `platformio.local.ini`: they can contain keys, passwords or
personal pictures. The same goes for maps and GPX files, which say where you go. They are all in `.gitignore`.

Test data must be invented, or under a free license and listed in [THIRD_PARTY.md](THIRD_PARTY.md): no real message,
key, phone number or recorded track.
