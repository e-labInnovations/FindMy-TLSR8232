#!/usr/bin/env python3
"""Patch a .keys file's advertisement key into a built FindMy firmware binary.

Usage: prep_fw.py <keyfile.keys> [build_dir]
"""
import sys
import os
from base64 import b64decode

if len(sys.argv) < 2:
    print(__doc__, file=sys.stderr)
    sys.exit(1)

in_keyfile = sys.argv[1]
build_dir = sys.argv[2] if len(sys.argv) > 2 else '_build'
fw_path = os.path.join(build_dir, 'FindMy.bin')

hashed_adv = ''
with open(in_keyfile) as keyfile:
    for line in keyfile:
        parts = line.rstrip('\n').split(': ', 1)
        if parts[0] == 'Advertisement key':
            hashed_adv = parts[1]
            break

if not hashed_adv:
    raise SystemExit('No "Advertisement key" line found in ' + in_keyfile)

adv = b64decode(hashed_adv)
if len(adv) != 28:
    raise SystemExit(f'Expected 28-byte advertisement key, got {len(adv)}')

sentinel = bytes([
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xef, 0xfe, 0xdd,
    0xcc, 0xbb, 0xaa, 0x99, 0x88, 0x77, 0x66, 0x55,
    0x44, 0x33, 0x22, 0x11,
])

fw = bytearray(open(fw_path, 'rb').read())
key_start = fw.find(sentinel)
if key_start < 0:
    raise SystemExit('Sentinel key bytes not found in ' + fw_path)

fw[key_start:key_start + 28] = adv

base = os.path.basename(in_keyfile)
if base.endswith('.keys'):
    base = base[:-5]
out_path = f'FindMy_{base}.bin'
with open(out_path, 'wb') as f:
    f.write(fw)

print(f'Patched key at offset 0x{key_start:x} -> {out_path}')
