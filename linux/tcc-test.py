#!/usr/bin/env python3
"""Compile and run linux/tcc-tests/ with the image's TinyCC, on Linux booted
through MBR -> Grifo -> init.app -> linux.app in wremu (ask-app.py): each
test both straight from memory (tcc -run) and as an FDPIC program (tcc -o),
and the two-file test from separately compiled objects too.  Every run
prints "NAME: PASS".
    tcc-test.py [--rootfs IMG] [--tarball TGZ]
--tarball extracts a TinyCC root over / first, to try a build without
rebuilding the root image.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
tests = root / "linux/tcc-tests"
parser = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--rootfs", type=Path, default=root / "linux/artifacts/linux.img")
parser.add_argument("--tarball", type=Path)
parser.add_argument("--cycles", type=int, default=12_000_000_000)
parser.add_argument("--output", type=Path, default=root / "linux/artifacts/tcc-test")
args = parser.parse_args()

sources = sorted(tests.glob("*.c"))
files = [f"{s.stem.upper()}.C={s}" for s in sources]
commands = ["cd /tmp"]
if args.tarball:
    files.append(f"TCCROOT.TGZ={args.tarball}")
    commands.append("tar xzf /mnt/sd/TCCROOT.TGZ -C /")
commands += [f"cp /mnt/sd/{s.stem.upper()}.C {s.name}" for s in sources]
# The card's 8.3 names are upper case; tcc takes ".c" for C.
runs = {
    "fdpic": ["tcc -run fdpic.c a b", "tcc -Wall -Werror -o fdpic fdpic.c && ./fdpic a b"],
    "ctor": ["tcc -run ctor.c", "tcc -o ctor ctor.c && ./ctor"],
    "files": ["tcc -run files.c", "tcc -o files files.c && ./files"],
    "multi": ["tcc multi2.c -run multi1.c",
              "tcc -o multi multi1.c multi2.c && ./multi",
              "tcc -c multi2.c && tcc -o multi multi1.c multi2.o && ./multi"],
}
for lines in runs.values():
    commands += lines
cmd = [sys.executable, str(root / "linux/ask-app.py"), "--rootfs", str(args.rootfs),
       "--cycles", str(args.cycles), "--output", str(args.output)]
for f in files:
    cmd += ["--file", f]
cmd.append("; ".join(commands))
subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
log = (args.output / "serial.log").read_text(errors="replace")
failed = 0
for name, lines in runs.items():
    passes = len(re.findall(rf"^{name}: PASS", log, re.M))
    ok = passes == len(lines)
    failed += not ok
    print(f"{'PASS' if ok else 'FAIL'}: {name}, {passes} of {len(lines)} runs")
if failed:
    raise SystemExit(f"{failed} failed; see {args.output / 'serial.log'}")
