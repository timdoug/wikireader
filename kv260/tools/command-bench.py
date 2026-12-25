#!/usr/bin/env python3
"""Run the KV260 Linux shell benchmark on a temporary copy of an ext4 image.

Pass kernel, DTB, disk, RAM and emulator paths as for guest-run.py.
Use the same input text and guest files for both sides of a comparison.
"""
import argparse
import csv
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
COMMANDS = ["echo BEGIN", "gzip -dc /text.gz | wc -c", "echo SORT",
            "gzip -dc /text.gz | sort | wc -l", "echo DILLO", "dillo --version", "echo END"]

# Hush can reap another finished job during "wait $pid". Wait for the
# group and require one success marker from each decompressor instead.
PARALLEL = """#!/bin/sh
echo PARALLEL
for i in 1 2 3 4
do
    (gzip -dc /text.gz > /dev/null && echo UNPACKED) &
done
wait
echo COMPLETE
"""


def report(profile, text, parallel=False):
    with profile.open() as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
    # Match output lines exactly. The shell also echoes the commands.
    markers = ["boot", "BEGIN", str(len(text)), "SORT", str(text.count(b"\n")),
               "DILLO", "END", "power off"]
    if parallel:
        markers[-1:-1] = ["PARALLEL", *["UNPACKED"] * 4, "COMPLETE"]
    seen = []
    version = None
    for row in rows:
        if markers[len(seen)] == "END" and row["console"].startswith("Dillo v"):
            version = row["console"]
        if row["console"] == markers[len(seen)]:
            seen.append(row)
            if len(seen) == len(markers):
                break
    if len(seen) != len(markers):
        raise ValueError(f"missing or unexpected result, wanted {markers[len(seen)]!r}")
    if not version:
        raise ValueError("missing Dillo version")
    print(f"Checked {len(text):,} bytes, {markers[4]} sorted lines and {version}")
    secondary = [k for k in seen[0] if k.startswith("cpu") and k.endswith("_words")]
    extra = f" {'all words':>13}" if secondary else ""
    print(f"{'interval':15} {'clocks':>13} {'CPU0 words':>13} {'CPU0 pairs':>13}{extra}")
    intervals = [("boot to shell", 0, 1), ("gunzip", 1, 2), ("sort", 3, 4),
                 ("Dillo version", 5, 6), ("BEGIN to END", 1, 6)]
    if parallel:
        intervals.append(("4 gunzips", 7, -2))
    for name, i, j in [*intervals, ("whole run", 0, -1)]:
        cycles, retired, pairs = (int(seen[j][k]) - int(seen[i][k])
                                  for k in ("clocks", "retired", "paired"))
        total = retired + pairs + sum(int(seen[j][k]) - int(seen[i][k]) for k in secondary)
        extra = f" {total:13,}" if secondary else ""
        print(f"{name:15} {cycles:13,} {retired + pairs:13,} {pairs:13,}{extra}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--profile", required=True, type=Path, help="output counter TSV")
    parser.add_argument("--parallel", action="store_true",
                        help="also time four concurrent decompressions of the same text")
    parser.add_argument("--text", type=Path, default=HERE.parent / "README.md")
    parser.add_argument("--report-only", action="store_true", help="read an existing TSV")
    args, guest = parser.parse_known_args()
    try:
        text = args.text.read_bytes()
        if not text.endswith(b"\n"):
            parser.error("input text must end in a newline")
        if args.report_only and guest:
            parser.error("guest options require a new run")
        if not args.report_only:
            with tempfile.TemporaryDirectory() as work:
                init = Path(work) / "inittab"
                init.write_text("::sysinit:/etc/init.d/rcS\nttyEP0::respawn:-/bin/sh\n")
                corpus = Path(work) / "text.gz"
                corpus.write_bytes(gzip.compress(text, compresslevel=9, mtime=0))
                commands = COMMANDS.copy()
                if args.parallel:
                    script = Path(work) / "parallel"
                    script.write_text(PARALLEL)
                    guest.extend(["--install", f"{script}:/parallel"])
                    commands.append("sh /parallel")
                command = [sys.executable, HERE / "guest-run.py",
                           "--emulator", HERE.parent / "build/linux-test",
                           "--mapped", "--write-through", "--core-time", "--ram", "256", *guest,
                           "--fast-poweroff", "--install", f"{init}:/etc/inittab",
                           "--install", f"{corpus}:/text.gz", *commands]
                env = dict(os.environ, LINUX_TEST_PROFILE=str(args.profile.resolve()))
                status = subprocess.run(command, env=env).returncode
                if status:
                    return status
        report(args.profile, text, args.parallel)
    except (OSError, KeyError, ValueError) as e:
        parser.error(str(e))
    return 0


if __name__ == "__main__":
    sys.exit(main())
