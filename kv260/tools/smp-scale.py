#!/usr/bin/env python3
"""Time four concurrent jobs of several decompressions each on the KV260 RTL.

Pass kernel, DTB, disk and emulator paths as for guest-run.py. Run it with
the ordinary DTB and with a copy whose bootargs add maxcpus=1 to separate
the scaling of the hardware from the placement of the jobs by Linux.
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
LOAD = """#!/bin/sh
echo PARALLEL
for i in 1 2 3 4
do
    (n=0; while [ $n -lt %d ]; do gzip -dc /text.gz > /dev/null; n=$((n+1)); done; echo UNPACKED) &
done
wait
echo COMPLETE
"""


def report(profile):
    with profile.open(newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    labels = [row["console"].strip() for row in rows]
    first = labels.index("PARALLEL")
    last = labels.index("COMPLETE", first)
    if labels[first:last].count("UNPACKED") != 4:
        raise ValueError("expected four finished jobs")

    def delta(name):
        return int(rows[last][name]) - int(rows[first][name])

    clocks = delta("clocks")
    words = [delta("retired") + delta("paired")]
    words += [delta(k) for k in rows[0] if k.startswith("cpu") and k.endswith("_words")]
    print(f"clocks                {clocks:13,}")
    print("words by CPU          " + " ".join(f"{w:,}" for w in words))
    if "smp_awake" in rows[0] and all(words):
        awake = delta("smp_awake")
        stalls = sum(delta(k) for k in ("smp_i_wait", "smp_d_wait", "smp_store_wait"))
        print(f"CPUs awake            {awake / clocks:13.2f}")
        print(f"words per awake clock {sum(words) / awake:13.3f}")
        print(f"memory stall share    {stalls / awake:13.3f}")
    else:
        print(f"words per clock       {sum(words) / clocks:13.3f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--profile", required=True, type=Path, help="output counter TSV")
    parser.add_argument("--text", type=Path, default=HERE.parent / "README.md")
    parser.add_argument("--rounds", type=int, default=4, help="decompressions in each job")
    parser.add_argument("--report-only", action="store_true", help="read an existing TSV")
    args, guest = parser.parse_known_args()
    try:
        if args.report_only and guest:
            parser.error("guest options require a new run")
        if not args.report_only:
            with tempfile.TemporaryDirectory() as work:
                init = Path(work) / "inittab"
                init.write_text("::sysinit:/etc/init.d/rcS\nttyEP0::respawn:-/bin/sh\n")
                corpus = Path(work) / "text.gz"
                corpus.write_bytes(gzip.compress(args.text.read_bytes(), compresslevel=9, mtime=0))
                script = Path(work) / "load"
                script.write_text(LOAD % args.rounds)
                command = [sys.executable, HERE / "guest-run.py",
                           "--emulator", HERE.parent / "build/linux-test",
                           "--mapped", "--write-through", "--core-time", "--ram", "256", *guest,
                           "--fast-poweroff", "--install", f"{init}:/etc/inittab",
                           "--install", f"{corpus}:/text.gz", "--install", f"{script}:/load",
                           "sh /load"]
                env = dict(os.environ, LINUX_TEST_PROFILE=str(args.profile.resolve()))
                status = subprocess.run(command, env=env).returncode
                if status:
                    return status
        report(args.profile)
    except (OSError, KeyError, ValueError) as e:
        parser.error(str(e))
    return 0


if __name__ == "__main__":
    sys.exit(main())
