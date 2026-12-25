"""Produit firmware-merged.bin, flashable à l'adresse 0x0 depuis n'importe quelle machine."""
Import("env")


def merge(source, target, env):
    out = env.subst("$BUILD_DIR/firmware-merged.bin")
    parts = [x for off, img in env.get("FLASH_EXTRA_IMAGES", []) for x in (off, env.subst(img))]
    cmd = ["$PYTHONEXE", "$OBJCOPY", "--chip", "esp32s3", "merge_bin", "-o", out,
           "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "16MB",
           *parts, "$ESP32_APP_OFFSET", env.subst("$BUILD_DIR/${PROGNAME}.bin")]
    env.Execute(env.VerboseAction(" ".join('"%s"' % c for c in cmd), "Fusion dans " + out))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge)
