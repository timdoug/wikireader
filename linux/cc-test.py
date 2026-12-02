#!/usr/bin/env python3
"""Compile and run linux/cc-tests/ with the image's C compilers, on Linux
booted through MBR -> Grifo -> init.app -> linux.app in wremu (ask-app.py).
TinyCC runs each test straight from memory (tcc -run) and as an FDPIC
program (tcc -o); PCC builds it as a program through GNU as and ld. The
two-file test is also built from separately compiled objects. Every run
prints "NAME: PASS".
    cc-test.py [--cc tcc|pcc] [--kernel APP] [--rootfs IMG] [--tarball TGZ]
--tarball extracts a root overlay over / first, to try a build without
rebuilding the root image.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
tests = root / "linux/cc-tests"
parser = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--cc", choices=("tcc", "pcc"), action="append",
                    help="the compiler to test, by default both")
parser.add_argument("--kernel", type=Path, default=root / "linux/artifacts/linux.app")
parser.add_argument("--rootfs", type=Path, default=root / "linux/artifacts/linux.img")
parser.add_argument("--tarball", type=Path)
parser.add_argument("--cycles", type=int, default=20_000_000_000)
parser.add_argument("--output", type=Path, default=root / "linux/artifacts/cc-test")
args = parser.parse_args()

runs = {
    "tcc": {
        "fdpic": ["tcc -run fdpic.c a b", "tcc -Wall -Werror -o fdpic fdpic.c && ./fdpic a b"],
        "ctor": ["tcc -run ctor.c", "tcc -o ctor ctor.c && ./ctor"],
        "files": ["tcc -run files.c", "tcc -o files files.c && ./files"],
        "multi": ["tcc multi2.c -run multi1.c",
                  "tcc -o multi multi1.c multi2.c && ./multi",
                  "tcc -c multi2.c && tcc -o multi multi1.c multi2.o && ./multi"],
    },
    "pcc": {
        "fdpic": ["pcc -O -o fdpic fdpic.c && ./fdpic a b"],
        "ctor": ["pcc -O -o ctor ctor.c && ./ctor"],
        "files": ["pcc -O -o files files.c && ./files"],
        "multi": ["pcc -O -o multi multi1.c multi2.c && ./multi",
                  "pcc -O -c multi2.c && pcc -O -o multi multi1.c multi2.o && ./multi"],
    },
}
compilers = args.cc or ["tcc", "pcc"]

sources = sorted(tests.glob("*.c"))
files = [f"{s.stem.upper()}.C={s}" for s in sources]
commands = ["cd /tmp"]
if args.tarball:
    files.append(f"CCROOT.TGZ={args.tarball}")
    commands.append("tar xzf /mnt/sd/CCROOT.TGZ -C /")
# The card's 8.3 names are upper case; the compilers take ".c" for C.
commands += [f"cp /mnt/sd/{s.stem.upper()}.C {s.name}" for s in sources]
for cc in compilers:
    for name, lines in runs[cc].items():
        # Each run's output carries the compiler, to count it apart.
        commands += [f"({line}) | sed 's/^/{cc} /'" for line in lines]
cmd = [sys.executable, str(root / "linux/ask-app.py"), "--kernel", str(args.kernel),
       "--rootfs", str(args.rootfs),
       "--cycles", str(args.cycles), "--output", str(args.output)]
for f in files:
    cmd += ["--file", f]
cmd.append("; ".join(commands))
subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
log = (args.output / "serial.log").read_text(errors="replace")
failed = 0
for cc in compilers:
    for name, lines in runs[cc].items():
        passes = len(re.findall(rf"^{cc} {name}: PASS", log, re.M))
        ok = passes == len(lines)
        failed += not ok
        print(f"{'PASS' if ok else 'FAIL'}: {cc} {name}, {passes} of {len(lines)} runs")
if failed:
    raise SystemExit(f"{failed} failed; see {args.output / 'serial.log'}")
