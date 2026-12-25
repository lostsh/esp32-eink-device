#!/bin/sh
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates the reader fonts (Noto Serif SemiCondensed, OFL license in src/reader/fonts/OFL.txt).
# Usage: scripts/gen_reader_fonts.sh <folder with the .ttf files>, downloaded from
# https://github.com/notofonts/notofonts.github.io/tree/main/fonts/NotoSerif/hinted/ttf
set -eu
ttf=$1
out=$(dirname "$0")/../src/reader/fonts
range=0x20-0x7E,0xA0-0x17F,0x192,0x218-0x21B,0x2010-0x2015,0x2018-0x2022,0x2026,0x202F,0x2030,0x2032,0x2033,0x2039,0x203A,0x2042,0x2070,0x2074-0x2079,0x20AC,0x2116,0x2122,0x2212
for size in 26 30 36; do
  for face in regular: italic:Italic bold:Bold; do
    npx --yes lv_font_conv@1.5.3 --bpp 4 --size $size --no-compress --format lvgl --lv-include lvgl.h \
      --font "$ttf/NotoSerif-SemiCondensed${face#*:}.ttf" -r $range -o "$out/font_read_${face%:*}_$size.c"
    # The generated header contains the local path of the .ttf.
    sed -i '/^ \* Opts:/d' "$out/font_read_${face%:*}_$size.c"
  done
done
