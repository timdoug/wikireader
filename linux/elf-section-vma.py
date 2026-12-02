#!/usr/bin/env python3
"""Set the addresses of sections in an ELF32 little-endian executable.

  elf-section-vma.py ELF NAME=ADDRESS...

Grifo loads an ELF by its section addresses.  The kernel's launcher image
gives its A0 RAM sections their load addresses in SDRAM this way (GNU
objcopy's --change-section-vma; llvm-objcopy changes addresses only in
relocatable files).  Only the section headers' sh_addr changes.
"""
import struct
import sys

path, changes = sys.argv[1], dict(a.split('=', 1) for a in sys.argv[2:])
data = bytearray(open(path, 'rb').read())
if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
    sys.exit(f'{path}: not a little-endian ELF32 file')
shoff, = struct.unpack_from('<I', data, 0x20)
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x2e)
strtab_off, = struct.unpack_from('<I', data, shoff + shstrndx * shentsize + 0x10)
done = set()
for i in range(shnum):
    hdr = shoff + i * shentsize
    name_off, = struct.unpack_from('<I', data, hdr)
    end = data.index(0, strtab_off + name_off)
    name = data[strtab_off + name_off:end].decode()
    if name in changes:
        struct.pack_into('<I', data, hdr + 0x0c, int(changes[name], 0))
        done.add(name)
missing = set(changes) - done
if missing:
    sys.exit(f'{path}: no section {", ".join(sorted(missing))}')
open(path, 'wb').write(data)
