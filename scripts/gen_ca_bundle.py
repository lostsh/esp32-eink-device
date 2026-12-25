# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Converts a PEM file of certificate authorities to data/ca_bundle.bin, in the format WiFiClientSecure expects.

uv run --with cryptography scripts/gen_ca_bundle.py /etc/ssl/certs/ca-certificates.crt
"""
import struct
import sys

from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

certs = x509.load_pem_x509_certificates(open(sys.argv[1], "rb").read())
entries = {}
for cert in certs:
    key = cert.public_key().public_bytes(Encoding.DER, PublicFormat.SubjectPublicKeyInfo)
    entries[cert.subject.public_bytes()] = key
# The board does a binary search on the subject: order matters.
with open("data/ca_bundle.bin", "wb") as out:
    out.write(struct.pack(">H", len(entries)))
    for name, key in sorted(entries.items()):
        out.write(struct.pack(">HH", len(name), len(key)) + name + key)
print(len(entries), "authorities")
