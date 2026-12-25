// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// The power-off images, from the folder set in platformio.ini ([off_images] dir).
// PlatformIO does not watch these files: run "pio run -t clean" after replacing one.
#define QUOTE(text) #text
#define PATH(file) QUOTE(file)

.section .rodata.off_images, "a"
.global offImage0, offImage1, offImage2, offImage3
.balign 4
offImage0: .incbin PATH(OFF_IMAGES_DIR/off_0.bin)
.balign 4
offImage1: .incbin PATH(OFF_IMAGES_DIR/off_1.bin)
.balign 4
offImage2: .incbin PATH(OFF_IMAGES_DIR/off_2.bin)
.balign 4
offImage3: .incbin PATH(OFF_IMAGES_DIR/off_3.bin)
