#!/bin/sh
# Build the CH552G USB-Blaster firmware: fetch the pinned upstream sources,
# apply blaster.patch and compile with SDCC (Homebrew: brew install sdcc).
# The image is written to the work directory (default /tmp/ch552-blaster,
# override with CH552_WORK) and compared with the committed usb_blaster.bin.
set -e

here=$(cd "$(dirname "$0")" && pwd)
work=${CH552_WORK:-/tmp/ch552-blaster}
rev=ed30b6f0a7c7d3a86cda35384f036687970abcd2 # the ch554_sdcc submodule is pinned by this commit
src=$work/CH55x-USB-Blaster

command -v sdcc >/dev/null || { echo "SDCC is needed (brew install sdcc)" >&2; exit 1; }
mkdir -p "$work"
[ -d "$src" ] || git clone -q https://github.com/dougg3/CH55x-USB-Blaster.git "$src"
git -C "$src" checkout -q -f "$rev"
git -C "$src" submodule update -q --init
git -C "$src" clean -q -fdx
git -C "$src" apply --whitespace=nowarn "$here/blaster.patch"
make -C "$src" usb_blaster.ihx > "$work/build.log" 2>&1 || { tail -20 "$work/build.log" >&2; exit 1; }

# Intel hex to binary, gaps filled with zero. The upstream Makefile calls
# objcopy for this, and macOS ships without it.
python3 - "$src/usb_blaster.ihx" "$work/usb_blaster.bin" <<'PY'
import sys
image = bytearray()
for line in open(sys.argv[1]):
    record = bytes.fromhex(line.strip()[1:])
    assert sum(record) & 255 == 0
    if record[3] == 0:
        address = record[1] << 8 | record[2]
        end = address + record[0]
        image.extend(bytes(max(0, end - len(image))))
        image[address:end] = record[4:-1]
open(sys.argv[2], "wb").write(image)
PY
echo "$work/usb_blaster.bin"
cmp "$work/usb_blaster.bin" "$here/usb_blaster.bin" && echo "identical to the committed image"
