# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compiles the published sqlite3.c with the options of src/map/sqlite_config.h."""
import hashlib
from pathlib import Path

Import("env")

# Of sqlite3.c 3.55.0. PlatformIO does not check what it downloads from an address: update it with platformio.ini.
SHA256 = "d16663a4682aed21b2e595c68d94758b94c1efba655636093cf18f12b4c1df5a"


def sqlite(env, node):
    path = node.srcnode().get_abspath()
    if hashlib.sha256(Path(path).read_bytes()).hexdigest() != SHA256:
        print(f"{path} is not the expected version of SQLite: see scripts/sqlite_options.py")
        env.Exit(1)
    own = env.Clone()
    own.Append(CPPDEFINES=["SQLITE_CUSTOM_INCLUDE=map/sqlite_config.h"], CCFLAGS=["-w"])
    return own.Object(node)


env.AddBuildMiddleware(sqlite, "*/sqlite3.c")
env.AddBuildMiddleware(lambda node: None, "*/sqlite/shell.c")  # the command line program
