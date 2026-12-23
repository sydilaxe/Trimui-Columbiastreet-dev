#!/usr/bin/env python3
"""The CA certificates the updater checks GitHub with, compiled into the app:
a PEM bundle (Mozilla's, as curl ships it) into a C array, NUL-terminated as
Mbed TLS wants it.

usage: mkcacert.py cacert.pem out.h"""
import sys

src, out = sys.argv[1], sys.argv[2]
data = open(src, 'rb').read()
if data.count(b'-----BEGIN CERTIFICATE-----') < 50:
    sys.exit(f'{src}: not a CA bundle (too few certificates)')
data += b'\0'
lines = []
for i in range(0, len(data), 24):
    lines.append(''.join(f'{b},' for b in data[i:i + 24]))
with open(out, 'w') as f:
    f.write(f'/* made by tools/mkcacert.py from {src}: do not edit */\n')
    f.write('static const unsigned char cacert_pem[] = {\n' + '\n'.join(lines) + '\n};\n')
