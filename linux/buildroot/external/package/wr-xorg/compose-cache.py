#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Precompile libX11's UTF-8 Compose table for little-endian C33 Linux."""
import ctypes
import locale
import os
from pathlib import Path
import struct
import sys
import tempfile


SOURCE = "/usr/share/X11/locale/en_US.UTF-8/Compose"


def compile_table(host, target, cache):
    # Buildroot already builds the same Xlib for xkbcomp. Its local
    # input method can parse the target table without an X server.
    locale.setlocale(locale.LC_CTYPE, "C.UTF-8")
    os.environ.update(XLOCALEDIR=str(target / "usr/share/X11/locale"),
                      XCOMPOSEFILE=f"{target}{SOURCE}",
                      XCOMPOSECACHE=f"{cache}={SOURCE}", HOME=str(cache))
    lib = ctypes.CDLL(str(host / "lib/libX11.so"))
    lib.XSetLocaleModifiers.restype = ctypes.c_char_p
    lib.XOpenIM.restype = ctypes.c_void_p
    lib.XCloseIM.argtypes = [ctypes.c_void_p]
    lib.XSetLocaleModifiers(b"@im=local")
    im = lib.XOpenIM(None, None, None, None)
    if not im:
        raise SystemExit("Cannot open the local UTF-8 input method")
    lib.XCloseIM(im)


def pack_table(file, dest):
    # See libX11 modules/im/ximcp/imLcIm.c and Ximint.h. The two KeySyms
    # in each DefTree are unsigned longs. All links and string offsets
    # within the tree are indices and survive the change in record size.
    header = struct.Struct("<12I")
    native = struct.Struct("@IIIILIIIL")
    c33 = struct.Struct("<9I")
    data = file.read_bytes()
    magic, version, tree, mb, wc, utf8, size, top, n, nm, nw, nu = header.unpack_from(data)
    if not (data[:4] == b"XimC" and version == 4 and 0 < top < n
            and file.name.startswith(f"l4_{native.size:03x}_")
            and data[header.size:tree] == SOURCE.encode() + b"\0UTF-8\0"
            and wc == tree + n * native.size and mb == wc + nw * 4
            and utf8 == mb + nm and len(data) == size == utf8 + nu):
        raise SystemExit("Unexpected libX11 Compose cache format")
    delta = (native.size - c33.size) * n
    result = bytearray(header.pack(magic, version, tree, mb - delta, wc - delta,
                                   utf8 - delta, size - delta, top, n, nm, nw, nu))
    result.extend(data[header.size:tree])
    result.extend(bytes(c33.size))  # Index zero is reserved and can be uninitialized.
    for entry in native.iter_unpack(data[tree + native.size:wc]):
        result.extend(c33.pack(*entry))
    result.extend(data[wc:])
    filename = file.name.replace(f"l4_{native.size:03x}_", f"l4_{c33.size:03x}_", 1)
    (dest / filename).write_bytes(result)


def main():
    host, target, dest = map(Path, sys.argv[1:])
    dest.mkdir(exist_ok=True)
    # A rebuild mustn't keep records made for an earlier Xlib or table.
    for old in dest.glob("l4_*"):
        old.unlink()
    # Xlib disables user cache writes for root. An uncached local input
    # method works too, at the cost of parsing the table on each open.
    if os.geteuid() == 0 or sys.byteorder != "little":
        print("Skipping Xlib Compose precompilation on this build host")
        return
    with tempfile.TemporaryDirectory(dir=dest) as scratch:
        compile_table(host, target, scratch)
        files = list(Path(scratch).iterdir())
        if len(files) != 1:
            raise SystemExit("Host Xlib didn't produce a Compose cache")
        pack_table(files[0], dest)


if __name__ == "__main__":
    main()
