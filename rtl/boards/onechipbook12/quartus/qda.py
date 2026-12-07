#!/usr/bin/env python3
"""List or extract an Altera .qda device-support archive.

The archive starts with a 32-bit header word. Each entry follows as a
little-endian u32 compressed length, a u16 zero, a u16 name length, the
name, and a zlib stream of that compressed length.

    qda.py list ARCHIVE
    qda.py extract ARCHIVE QUARTUS_ROOTDIR
"""
import os
import struct
import sys
import zlib


def entries(data):
    pos = 4
    while pos < len(data):
        length, _, name_length = struct.unpack_from('<IHH', data, pos)
        pos += 8
        name = data[pos:pos + name_length].decode()
        pos += name_length
        yield name, zlib.decompress(data[pos:pos + length])
        pos += length


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('list', 'extract'):
        sys.exit(__doc__)
    with open(sys.argv[2], 'rb') as f:
        data = f.read()
    for name, body in entries(data):
        if sys.argv[1] == 'list':
            print(f'{len(body):10d} {name}')
            continue
        dest = os.path.join(sys.argv[3], name)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, 'wb') as f:
            f.write(body)


main()
