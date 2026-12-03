#!/usr/bin/env python3
"""Compare a MAME snapshot PNG with a wremu screen.pgm; crosshair pixels are skipped."""
import struct, sys, zlib
def png_rgb(path):
    d = open(path, 'rb').read(); i = 8; idat = b''
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i+8]); body = d[i+8:i+8+n]; i += 12 + n
        if t == b'IHDR': w, h, depth, ctype = struct.unpack('>IIBB', body[:10])
        elif t == b'IDAT': idat += body
    bpp = {2: 3, 6: 4}[ctype]; raw = zlib.decompress(idat); stride = w * bpp
    rows, prev, p = [], bytearray(stride), 0
    for y in range(h):
        f = raw[p]; line = bytearray(raw[p+1:p+1+stride]); p += 1 + stride
        for x in range(stride):
            a = line[x-bpp] if x >= bpp else 0; b = prev[x]; c = prev[x-bpp] if x >= bpp else 0
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + b) & 255
            elif f == 3: line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append([tuple(line[x*bpp:x*bpp+3]) for x in range(w)]); prev = line
    return w, h, rows
def pgm(path):
    d = open(path, 'rb').read(); parts = d.split(maxsplit=4)
    w, h = int(parts[1]), int(parts[2]); px = parts[4]
    return w, h, [list(px[y*w:(y+1)*w]) for y in range(h)]
mw, mh, m = png_rgb(sys.argv[1]); ww, wh, wr = pgm(sys.argv[2])
diff = skipped = 0
for y in range(min(mh, wh)):
    for x in range(min(mw, ww)):
        r, g, b = m[y][x]
        if r > 150 and g < 120:      # crosshair
            skipped += 1; continue
        dark_m = (r + g + b) < 384; dark_w = wr[y][x] < 128
        diff += dark_m != dark_w
print(f"mame {mw}x{mh} wremu {ww}x{wh}: {diff} differing pixels, {skipped} crosshair pixels skipped")
