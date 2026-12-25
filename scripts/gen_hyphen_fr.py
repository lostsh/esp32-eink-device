#!/usr/bin/env python3
"""Convertit les motifs de césure de TeX en table triée pour src/reader/hyphen.cpp.

Usage : gen_hyphen_fr.py hyph-fr.tex > src/reader/hyphen_fr.inc
Source : https://github.com/hyphenation/tex-hyphen (hyph-fr.tex, V2.13, licence MIT)
"""
import re
import sys

text = open(sys.argv[1], encoding="utf-8").read()
notice = [line for line in text.splitlines() if line.startswith("%")]
licence = notice[: next(i for i, l in enumerate(notice) if "hyphenmins" in l)]
body = re.search(r"\\patterns\{(.*?)\n\}", text, re.S).group(1)
rows = {}
for line in body.splitlines():
    for pattern in line.split("%")[0].split():
        letters, levels = "", "0"
        for c in pattern.replace("’", "'"):
            if c.isdigit():
                levels = levels[:-1] + c
            else:
                letters += c
                levels += "0"
        rows[letters.encode("cp1252")] = levels
print("\n".join("//" + l[1:] for l in licence))
print("// Généré par scripts/gen_hyphen_fr.py : {lettres en Windows-1252, niveaux avant chaque lettre et à la fin}.")
for letters, levels in sorted(rows.items()):
    escaped = "".join(chr(b) if b < 0x80 else '\\x%02x""' % b for b in letters)
    print('{"%s", "%s"},' % (escaped, levels))
