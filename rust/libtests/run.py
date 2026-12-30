#!/usr/bin/env python3
"""Run the test suites of core and alloc, built by build.sh, under C33 Linux
and report each program's result line and its failures.

    run.py [--mmu] [NAME...]      e.g. core-slice alloc-1; all by default

They run in wremu, booted the device's way through linux/ask-app.py, one
program a boot.  Each test runs on a thread of its own, and the default
2 MB stack is that much memory without an MMU; after a few thousand tests
the next one could not be found contiguous, so RUST_MIN_STACK makes it
256 KB.

--mmu runs the programs built with WR_RUST_BACKEND=llvm-mmu with qemu-c33
in the wr-linux VM, which mounts this checkout, four at a time.
"""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
TARGET = "c33-unknown-linux-musl"
MMU_TARGET = "c33mmu-unknown-linux-musl"
QEMU = "$HOME/wr-linux/qemu-c33-work/qemu-11.2.0/build-static/qemu-c33"


def programs(target):
    listing = HERE / "target" / target / "tests.txt"
    if not listing.exists():
        raise SystemExit(f"no {listing}: run build.sh")
    return dict(line.split(maxsplit=1) for line in listing.read_text().splitlines())


def run(name, path):
    out = HERE / "ask" / name
    subprocess.run(
        [sys.executable, str(ROOT / "linux/ask-app.py"),
         "--cycles", "200000000000", "--file", f"test.bin={path}",
         "--output", str(out),
         # Straight to the serial console, so serial.log shows progress
         # (a character a test) while it runs.
         "RUST_MIN_STACK=262144 /mnt/sd/test.bin --test-threads=1 -q; echo rc=$?"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return (out / "serial.log").read_text(errors="replace").replace("\r", "")


def run_mmu(name, path):
    result = subprocess.run(
        ["limactl", "shell", "--workdir", "/tmp", "wr-linux", "--", "sh", "-c",
         f"nice {QEMU} '{path}' -q; s=$?; echo; echo rc=$s"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = result.stdout.decode(errors="replace")
    out = HERE / "ask" / f"{name}-mmu.log"
    out.parent.mkdir(exist_ok=True)
    out.write_text(log)
    return log


def report(name, log):
    """Print the result and return the passed and failed counts, or None for
    a program that did not finish."""
    rc = re.search(r"^rc=(\d+)", log, re.M)
    summary = re.search(r"test result: .* (\d+) passed; (\d+) failed;.*", log)
    print(f"{name}: rc={rc.group(1) if rc else '?'} "
          f"{summary.group(0) if summary else 'no result line'}", flush=True)
    for failure in sorted(set(re.findall(r"^    (\S+)$", log, re.M))):
        print(f"    FAILED {failure}", flush=True)
    for m in re.findall(r"nommu: .*|Segmentation fault|Illegal instruction|panicked at .*", log):
        if not summary or int(summary.group(2)):
            print(f"    {m}", flush=True)
    return (int(summary.group(1)), int(summary.group(2))) if summary and rc else None


def main():
    args = sys.argv[1:]
    mmu = "--mmu" in args
    found = programs(MMU_TARGET if mmu else TARGET)
    names = [a for a in args if a != "--mmu"] or list(found)
    unknown = [n for n in names if n not in found]
    if unknown:
        raise SystemExit(f"unknown: {' '.join(unknown)}; there are {' '.join(found)}")
    with ThreadPoolExecutor(4 if mmu else 1) as pool:
        logs = pool.map(lambda n: (run_mmu if mmu else run)(n, found[n]), names)
        results = [report(name, log) for name, log in zip(names, logs)]
    finished = [r for r in results if r]
    passed, failed = (sum(r[i] for r in finished) for i in (0, 1))
    print(f"{len(finished)} of {len(results)} programs finished: {passed} passed, {failed} failed")
    return failed != 0 or len(finished) != len(results)


if __name__ == "__main__":
    sys.exit(main())
