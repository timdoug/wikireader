#!/usr/bin/env python3
"""List the functions in a BL702 ELF that load an address in the mask ROM
(0x21000000..0x2101ffff), from riscv64-unknown-elf-objdump -d output."""
import re, subprocess, sys
dis = subprocess.run(['riscv64-unknown-elf-objdump', '-d', sys.argv[1]],
                     capture_output=True, text=True, check=True).stdout
func, hits = None, {}
for line in dis.splitlines():
    m = re.match(r'^[0-9a-f]+ <(.+)>:$', line)
    if m:
        func = m.group(1)
        continue
    m = re.search(r'\blui\s+\w+,0x(210[01][0-9a-f])\b', line)
    if m:
        hits.setdefault(func, set()).add(m.group(1))
for f in sorted(hits):
    print(f'{f:50s} {" ".join(sorted(hits[f]))}')
print(f'{len(hits)} functions', file=sys.stderr)

# A ROM address may also sit in data as a function pointer: scan every
# aligned word of the loaded image (a code word may match by chance).
import struct, tempfile
with tempfile.NamedTemporaryFile() as t:
    subprocess.run(['riscv64-unknown-elf-objcopy', '-O', 'binary', sys.argv[1], t.name], check=True)
    img = open(t.name, 'rb').read()
words = [(4 * i, w) for i, (w,) in enumerate(struct.iter_unpack('<I', img[:len(img) & ~3]))
         if 0x21000000 <= w < 0x21020000]
print(f'{len(words)} ROM-range words in the image: {[(hex(o), hex(w)) for o, w in words[:8]]}',
      file=sys.stderr)
