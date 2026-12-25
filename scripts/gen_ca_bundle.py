"""Convertit un fichier PEM d'autorités en data/ca_bundle.bin, au format attendu par WiFiClientSecure.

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
# La carte cherche par dichotomie sur le sujet : l'ordre compte.
with open("data/ca_bundle.bin", "wb") as out:
    out.write(struct.pack(">H", len(entries)))
    for name, key in sorted(entries.items()):
        out.write(struct.pack(">HH", len(name), len(key)) + name + key)
print(len(entries), "autorités")
