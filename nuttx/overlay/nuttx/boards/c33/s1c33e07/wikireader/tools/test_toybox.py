#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run Toybox commands on the device, from a script on the card.

The commands in check.sh are the ones where the NuttX port differs from a
process-per-command system: archives written and read by name and through
pipes, commands that compare file identity, code written for an unsigned
char, and memory left allocated at exit.  The expected digests and the reference archive come from the host, and
an archive made on the device is unpacked on the host.
"""

import argparse
import base64
import hashlib
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile

import wr_boot

SCRIPT = "check.sh"
DATA = b"".join(b"%d line-%d\n" % (i * 7 % 101, i) for i in range(300))
BC = b"scale=2\n1/2\nx=5\nx*2\nscale=20\nsqrt(2)\n"
OTHER = DATA.replace(b"line-150\n", b"LINE-150\n")


def reference_archive():
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w",
                      format=tarfile.GNU_FORMAT) as archive:
        info = tarfile.TarInfo("ref/data")
        info.size = len(DATA)
        archive.addfile(info, io.BytesIO(DATA))
    return buffer.getvalue()


def expected():
    md5 = hashlib.md5(DATA).hexdigest()
    tree = ["x/", "x/d", "x/h", "x/sub/", "x/sub/deep"]
    return {
        "create": ["removing leading '/' from member names"]
                  + ["tmp/" + name for name in tree],
        "chdir": tree,
        "pipe": ["x/h"],
        "gzip": tree,
        "gzip-detect": tree,
        "gzip-detect-pipe": tree,
        "self": ["tar: 'self.tar' file is the archive; not dumped",
                 "tar: had errors", "./", "./h"],
        "extract": [f"{md5}  -", "deep"],
        "host-archive": [f"{md5}  -"],
        "sha3sum": [hashlib.sha3_256(DATA).hexdigest() + "  /sd/data.txt",
                    hashlib.sha3_224(DATA).hexdigest()],
        "find": ["/tmp/x/d", "/tmp/x/h", "/tmp/x/sub/deep"],
        "du": ["5"],
        "cp": ["hello"],
        "ef": ["1", "0"],
        "cpio": ["x/h"],
        "status": ["1", "0", "tar: /tmp/none: Unknown error 2",
                   "tar: had errors", "1"],
        "bc": [".50", "10", "1.41421356237309504880"],
    }


def check_sections(sections):
    problems = []
    for name, want in expected().items():
        got = sections.get(name)
        if got != want:
            problems.append(f"{name}: expected {want}, got {got}")

    diff = sections.get("diff", [])
    for line in ("-hello", "+deep", "-40 line-150", "+40 LINE-150"):
        if line not in diff:
            problems.append(f"diff: {line!r} is missing from {diff}")

    # A repeat of the same commands leaves the heap unchanged.  The limit
    # leaves room for a block that the kernel allocated in between.
    try:
        used = [int(sections[name][1].split()[1])
                for name in ("heap-before", "heap-after")]
        if used[1] - used[0] > 256:
            problems.append(f"heap: {used[1] - used[0]} bytes left allocated")
    except (KeyError, IndexError, ValueError):
        problems.append("heap: no output from free")

    try:
        raw = base64.b64decode("".join(sections.get("archive", [])),
                               validate=True)
        with tarfile.open(fileobj=io.BytesIO(raw)) as archive:
            if archive.extractfile("x/h").read() != b"hello\n":
                problems.append("archive: wrong contents on the host")
    except (ValueError, KeyError, tarfile.TarError) as error:
        problems.append(f"archive: unreadable on the host: {error}")
    return problems


def main():
    root = Path(__file__).resolve().parents[5]
    here = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wikireader", type=Path,
                        default=Path.home() / "wikireader")
    parser.add_argument("--image", type=Path, default=root / "nuttx")
    parser.add_argument("--out", type=Path,
                        default=root / "build/wikireader/toybox")
    parser.add_argument("--limit", type=int,
                        default=3_000_000_000 + wr_boot.BOOT_CYCLES)
    args = parser.parse_args()

    emulator = args.wikireader.resolve() / "emulator/wremu"
    if not emulator.exists():
        print(f"SKIP: {emulator} is missing; build the emulator first")
        return 0

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    card = out / "card.img"
    wr_boot.make_card(card, args.image.resolve(), args.wikireader,
                      {SCRIPT: (here / SCRIPT).read_bytes(),
                       "data.txt": DATA, "other.txt": OTHER,
                       "ref.tar": reference_archive(),
                       "check.bc": BC})
    flash = wr_boot.make_flash(out, args.wikireader)

    (out / "input.txt").write_text(f"sh /sd/{SCRIPT}\n")
    command = [str(emulator), "-R", *wr_boot.boot_args(card, flash),
               "-n", str(args.limit),
               "--uart-input", str(out / "input.txt"),
               "--uart-start", wr_boot.UART_START, "--uart-gap", "300000"]
    with (out / "toybox.log").open("w") as log:
        subprocess.run(command, cwd=out, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=1800,
                       env={**os.environ, "WREMU_HOLD_MS": "33"})

    text = (out / "toybox.log").read_bytes().decode(errors="replace")
    text = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", text.replace("\r", ""))
    (out / "console.txt").write_text(text)

    # NSH prints "sh [pid:priority]" for each half of a pipeline.
    text = re.sub(r"^sh \[\d+:\d+\]\n", "", text, flags=re.M)
    sections = {}
    name = None
    for line in text.splitlines():
        if line.startswith("T:"):
            name = line[2:]
            sections[name] = []
        elif name:
            sections[name].append(line)

    problems = check_sections(sections)
    if "end" not in sections:
        problems.append("check.sh did not reach the last line")
    if problems:
        for problem in problems:
            print(f"   {problem}")
        raise SystemExit(f"see {out / 'console.txt'}")

    print(f"PASS: Toybox, {len(expected()) + 3} groups of commands from the "
          f"card; {out / 'console.txt'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
