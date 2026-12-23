#!/usr/bin/env python3
"""Check C33 Linux ELF import slots across functions and object files."""
import argparse
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory


def check(prefix, qemu, compiler_dir):
    target = "c33mmu-linux-musl"
    tools = prefix / "bin" / target
    gcc = [f"{tools}-gcc", "-O2", "-fPIC", "-ffunction-sections"]
    if compiler_dir:
        gcc.append(f"-B{compiler_dir}/")

    with TemporaryDirectory() as tmp:
        def run(*args):
            return subprocess.check_output(args, cwd=tmp, text=True)

        # Refer to two different globals through the same file-local name.
        # A shared slot for that name would silently pick one of the two.
        Path(tmp, "lib.c").write_text("""
int imported = 41, left = 11, right = 22;
int *address(void) { return &imported; }
""")
        Path(tmp, "a.c").write_text("""
extern int imported, discarded;
static int local __attribute__((weakref("left")));
int *first(void) { return &imported; }
int *second(void) { return &imported; }
int *alias(void) { return &local; }
int *unused(void) { return &discarded; }
""")
        Path(tmp, "b.c").write_text("""
extern int imported, absent __attribute__((weak));
extern int *first(void), *second(void), *address(void), *alias(void);
static int local __attribute__((weakref("right")));
int main(void) {
    if (&absent || first() != &imported || second() != address()) return 1;
    if (*alias() != 11 || local != 22) return 2;
    *second() += 1;
    return *first() != 42;
}
""")
        run(*gcc, "-shared", "lib.c", "-o", "libprobe.so")
        run(*gcc, "-c", "a.c", "b.c")
        for objects in (("a.o", "b.o"), ("b.o", "a.o")):
            run(*gcc, "-pie", "-Wl,--gc-sections,-z,relro,-z,now",
                *objects, "-L.", "-lprobe", "-o", "probe")
            relocs = run(f"{tools}-readelf", "-rW", "probe")
            slots = re.findall(r"(?m)^\s*(\w+)\s+\w+\s+R_C33_32\s+\w+\s+(\S+)", relocs)
            names = [name for _, name in slots]
            for name in ("imported", "left", "right"):
                if names.count(name) != 1:
                    raise SystemExit(f"Expected one relocation for {name} in {names}")
            symbols = run(f"{tools}-readelf", "--dyn-syms", "-W", "probe")
            if ".refptr." in symbols or "discarded" in symbols:
                raise SystemExit("Leaked an import slot or retained an unused symbol")
            headers = run(f"{tools}-readelf", "-lW", "probe")
            address = next(int(off, 16) for off, name in slots if name == "imported")
            regions = [line.split() for line in headers.splitlines() if "GNU_RELRO" in line]
            if not any(0 <= address - int(h[2], 16) <= int(h[5], 16) - 4 for h in regions):
                raise SystemExit("Shared address lies outside GNU_RELRO")
            if qemu:
                run(qemu, "-L", prefix / target / "sysroot", "-E",
                    "LD_LIBRARY_PATH=.", "./probe")
    print("C33 import slots passed both link orders" + (" and execution" if qemu else ""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path)
    parser.add_argument("--qemu", help="also execute the linked binaries in qemu-c33")
    parser.add_argument("--compiler-dir", type=Path, help="directory with a test cc1")
    args = parser.parse_args()
    if args.qemu and os.path.dirname(args.qemu):
        args.qemu = os.path.abspath(args.qemu)
    check(args.prefix.resolve(), args.qemu,
          args.compiler_dir.resolve() if args.compiler_dir else None)
