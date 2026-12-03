#!/usr/bin/env python3
"""Convert a binary PGM (P5) to PNG, optionally scaled, with no dependencies."""
import struct, sys, zlib
def read_pgm(path):
    data = open(path, 'rb').read()
    tokens, i = [], 0
    while len(tokens) < 4:
        while data[i:i+1].isspace(): i += 1
        if data[i:i+1] == b'#':
            while data[i:i+1] not in (b'\n', b''): i += 1
            continue
        j = i
        while not data[j:j+1].isspace(): j += 1
        tokens.append(data[i:j]); i = j
    i += 1
    w, h = int(tokens[1]), int(tokens[2])
    return w, h, data[i:i + w * h]
def write_png(path, w, h, pixels, scale):
    rows = b''
    for y in range(h):
        row = pixels[y * w:(y + 1) * w]
        row = bytes(p for p in row for _ in range(scale))
        rows += (b'\0' + row) * scale
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w * scale, h * scale, 8, 0, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b'')
    open(path, 'wb').write(png)
w, h, px = read_pgm(sys.argv[1])
write_png(sys.argv[2], w, h, px, int(sys.argv[3]) if len(sys.argv) > 3 else 2)
