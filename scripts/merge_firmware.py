# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds firmware-merged.bin, which can be flashed at address 0x0 from any machine."""
Import("env")


def merge(source, target, env):
    out = env.subst("$BUILD_DIR/firmware-merged.bin")
    parts = [x for off, img in env.get("FLASH_EXTRA_IMAGES", []) for x in (off, env.subst(img))]
    cmd = ["$PYTHONEXE", "$OBJCOPY", "--chip", "esp32s3", "merge_bin", "-o", out,
           "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "16MB",
           *parts, "$ESP32_APP_OFFSET", env.subst("$BUILD_DIR/${PROGNAME}.bin")]
    env.Execute(env.VerboseAction(" ".join('"%s"' % c for c in cmd), "Merging into " + out))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge)
