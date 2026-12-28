#!/usr/bin/env python3
"""Run the card's `r` under C33 Linux in wremu, booted the device's way (MBR
flash -> Grifo -> init.app -> linux.app, through linux/ask-app.py), and
check what Rust's standard library did: arguments, the environment, a file
round trip, four threads over a channel, and a clock; and that panics
unwind: caught, destructors run, across a thread join.  The FAT fixture
cannot make folders, so the shell puts r in /mnt/sd/bin first."""

import argparse
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=("gcc", "llvm"), default="gcc")
    parser.add_argument("--kernel", type=Path)
    parser.add_argument("--rootfs", type=Path)
    args = parser.parse_args()
    suffix = "-llvm" if args.backend == "llvm" else ""
    image_dir = ROOT / "linux/artifacts"
    if suffix:
        image_dir /= "llvm"
    image_args = ["--kernel", str(args.kernel or image_dir / "linux.app"),
                  "--rootfs", str(args.rootfs or image_dir / "linux.img")]
    programs = {name: ROOT / f"rust/{name}/{name}{suffix}.bin"
                for name in ("stdhello", "unwindtest", "sdprobe")}
    for program in programs.values():
        if not program.exists():
            raise SystemExit(f"missing: {program} (rust/build-linux.sh)")
    log_dir = "llvm" if suffix else ""
    out = ROOT / "rust/stdhello/ask" / log_dir
    result = subprocess.run(
        [sys.executable, str(ROOT / "linux/ask-app.py"), *image_args,
         "--file", f"stdhello.bin={programs['stdhello']}",
         "--file", f"unwind.bin={programs['unwindtest']}",
         "--file", f"sdprobe.bin={programs['sdprobe']}",
         "--file", f"r.sh={ROOT / 'rust/card/bin/r'}", "--output", str(out),
         "mkdir -p /mnt/sd/bin && cp /mnt/sd/r.sh /mnt/sd/bin/r && r && cat /mnt/sd/rust.txt"],
        capture_output=True, timeout=600)
    log = (result.stdout + result.stderr).decode(errors="replace").replace("\r", "")
    sums = ", ".join(f"{i}: {500500 * (i + 1)}" for i in range(4))
    expected = [
        'stdhello: 3 args, first Some("/mnt/sd/stdhello.bin")',
        'stdhello: HOME=Some("/root")',
        "stdhello: file round trip: written by Rust on the C33",
        f"stdhello: thread sums {{{sums}}}",
        'unwindtest: caught "bottom reached", drops 0x1f',
        'unwindtest: thread panicked with &str "thread 7"',
        "unwindtest: second panic caught true, drops 0x11f",
        "unwindtest: done",
    ]
    missing = [line for line in expected if line not in log]
    if (missing or "panicked at" in log or "PASS (rust.txt)" not in log
            or not re.search(r"stdhello: done in [\d.]+m?s", log)):
        print(log, file=sys.stderr)
        raise SystemExit("stdhello failed; missing: " + ", ".join(missing or ["done"]))
    print("rust passed under C33 Linux: std (args, env, files, threads, channel, "
          "time) and unwinding panics")


if __name__ == "__main__":
    main()
