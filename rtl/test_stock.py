#!/usr/bin/env python3
"""Compare real firmware boot and touch input with both CPU implementations."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import re
import subprocess


FRAME_HEADER = b"P5\n240 208\n255\n"
KEYBOARD_CYCLE = 180_000_000


def run(cpu, flash, card, work_dir, keys):
    work_dir.mkdir(parents=True, exist_ok=True)
    frame = work_dir / "screen.pgm"
    frame.unlink(missing_ok=True)
    command = [cpu, "-V", "-e", flash, "-c", card, "-n", "250000000"]
    if keys:
        command += ["-K", f"{KEYBOARD_CYCLE},{keys}"]
    with (work_dir / "run.log").open("wb") as log:
        subprocess.run(command, cwd=work_dir, stdout=log, stderr=subprocess.STDOUT, check=True)
    log = (work_dir / "run.log").read_text(errors="replace")
    for marker in ("load: kernel.elf", "traps_init", "Mahatma super slim kernel", "panel driving"):
        if marker not in log:
            raise RuntimeError(f"{work_dir}: missing {marker!r}")
    if keys and not re.search(r"--- touch: [1-9]\d* events, [1-9]\d* bytes read,", log):
        raise RuntimeError(f"{work_dir}: firmware received no touch events")
    pixels = frame.read_bytes()
    if not pixels.startswith(FRAME_HEADER) or len(pixels) != len(FRAME_HEADER) + 240 * 208:
        raise RuntimeError(f"{work_dir}: expected a 240×208 framebuffer")
    if len(set(pixels[len(FRAME_HEADER):])) < 2:
        raise RuntimeError(f"{work_dir}: framebuffer is blank")
    return pixels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("reference", "rtl", "flash", "card", "out"):
        parser.add_argument(f"--{arg}", type=Path, required=True)
    parser.add_argument("--keys", default="", help="type this text on the stock on-screen keyboard")
    args = parser.parse_args()
    flash, card = args.flash.resolve(), args.card.resolve()
    if not flash.is_file() or not card.is_file():
        parser.error("--flash and --card must be regular image files")

    with ThreadPoolExecutor(max_workers=2) as pool:
        reference = pool.submit(run, args.reference.resolve(), flash, card, args.out / "reference", args.keys)
        rtl = pool.submit(run, args.rtl.resolve(), flash, card, args.out / "rtl", args.keys)
        expected, actual = reference.result(), rtl.result()
    if actual != expected:
        raise SystemExit(f"Firmware boot screens differ. See {args.out}")
    print(f"Stock firmware framebuffer matches (SHA-256 {hashlib.sha256(actual).hexdigest()})")


if __name__ == "__main__":
    main()
