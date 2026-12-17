#!/usr/bin/env python3
"""Compare bram_test.sv page checksums from the serial port with a flash image."""
import re
import sys


def fletcher_pages(image):
    for page in range(256):
        a = b = 0
        for byte in image[page * 256:(page + 1) * 256]:
            a = (a + byte) & 0xffff
            b = (b + a) & 0xffff
        yield page, a, b


def main():
    if len(sys.argv) != 3:
        raise SystemExit("Usage: bram_check.py FLASH_IMAGE SERIAL_LOG")
    image = open(sys.argv[1], 'rb').read()
    if len(image) != 65536:
        raise SystemExit("The flash image must be 64 KiB")
    text = open(sys.argv[2], 'rb').read().decode(errors='replace')
    seen = {int(p, 16): (int(s[:4], 16), int(s[4:], 16))
            for p, s in re.findall(r'^([0-9a-f]{2}) ([0-9a-f]{8})\r?$', text, re.MULTILINE)}
    bad = missing = 0
    for page, a, b in fletcher_pages(image):
        if page not in seen:
            missing += 1
        elif seen[page] != (a, b):
            bad += 1
            print(f"page {page:02x}: board {seen[page][0]:04x}{seen[page][1]:04x}, "
                  f"image {a:04x}{b:04x}")
    print(f"{256 - bad - missing} pages match, {bad} differ, {missing} missing")
    sys.exit(1 if bad or missing else 0)


if __name__ == '__main__':
    main()
