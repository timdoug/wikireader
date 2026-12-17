#!/usr/bin/env python3
"""Fill in the BL702 boot header of a flash image built by the Bouffalo SDK.

Layout (176 bytes, little endian), from fw_header.h in the SDK and
libs/bl702/img_create_do.py + bflb_efuse_boothd_create.py in the MIT
bflb-mcu-tool:
  0x00 'BFNP'  0x04 revision
  0x08 'FCFG'  0x0c flash config (84 bytes)  0x60 CRC32 of 0x0c..0x60
  0x64 'PCFG'  0x68 clock config (8 bytes)   0x70 CRC32 of 0x68..0x70
  0x74 boot_cfg (byte 0x76: bit0 crc_ignore, bit1 hash_ignore)
  0x78 image length  0x80 image offset in flash
  0x84 SHA-256 of the image  0xac CRC32 of 0x00..0xac
"""
import argparse, hashlib, struct, sys, zlib

HDR = 176

def crc(b):
    return struct.pack('<I', zlib.crc32(b))

def describe(img):
    h = img[:HDR]
    bc = h[0x74:0x78]
    off = struct.unpack_from('<I', h, 0x80)[0]
    n = struct.unpack_from('<I', h, 0x78)[0]
    body = img[off:off + n]
    out = {
        'magic': h[0:4], 'boot_cfg': bc.hex(), 'crc_ignore': bc[2] & 1,
        'hash_ignore': (bc[2] >> 1) & 1, 'img_len': n, 'img_offset': off,
        'flash_crc_ok': h[0x60:0x64] == crc(h[0x0c:0x60]),
        'clk_crc_ok': h[0x70:0x74] == crc(h[0x68:0x70]),
        'hdr_crc_ok': h[0xac:0xb0] == crc(h[0:0xac]),
        'hash_ok': h[0x84:0xa4] == hashlib.sha256(body).digest(),
        'hash_field': h[0x84:0xa4].hex(),
    }
    return out

def fill(img, check_all):
    img = bytearray(img)
    assert img[0:4] == b'BFNP' and img[8:12] == b'FCFG' and img[0x64:0x68] == b'PCFG'
    off = struct.unpack_from('<I', img, 0x80)[0]
    body = bytes(img[off:])
    body += bytes(-len(body) % 16)          # the vendor tool pads to 16 bytes
    img = img[:off] + body
    if check_all:                            # ROM checks CRCs and the hash
        img[0x76] &= ~0x03
    img[0x60:0x64] = crc(img[0x0c:0x60])
    img[0x70:0x74] = crc(img[0x68:0x70])
    struct.pack_into('<I', img, 0x78, len(body))
    if not (img[0x76] >> 1) & 1:
        img[0x84:0xa4] = hashlib.sha256(body).digest()
    if not img[0x76] & 1:
        img[0xac:0xb0] = crc(img[0:0xac])
    return bytes(img)

def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('image')
    p.add_argument('-o', '--output')
    p.add_argument('--check-all', action='store_true',
                   help='clear crc_ignore and hash_ignore so the ROM verifies both')
    a = p.parse_args()
    img = open(a.image, 'rb').read()
    if not a.output:
        for k, v in describe(img).items():
            print(f'{k:12} {v}')
        return
    open(a.output, 'wb').write(fill(img, a.check_all))

if __name__ == '__main__':
    main()
