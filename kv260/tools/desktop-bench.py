#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot a disposable C33 desktop and measure its X11 applications.

Pass guest-run.py options such as --disk, --ram, --emulator and --timeout.
Use --core-time in simulation. Add --mapped --write-through for linux-test.
Repeat --only to combine workloads in one boot. Xorg starts with direct
scanout, then Fluxbox starts for the tests that need window management.
"""
import argparse
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
BROWSER = {"browser": "--discussion", "typing": "--typing",
           "browser-drag": "--drag ./drag-bench"}
MANAGED = ("drag", *BROWSER)
WORKLOADS = ("paint", "gears", *MANAGED)

# 400x400, double-buffered RGB888, 16-bit depth. These poses come from
# the KV260 C33 software renderer before binary32 acceleration.
POSES = [
    "GEARS angle 0 rgba ed8cf074 depth 3c09263a",
    "GEARS angle 13 rgba 325963eb depth fd7d84ed",
    "GEARS angle 61 rgba 786a0e3c depth 7ef4c82f",
    "GEARS angle 277 rgba 786a0e3c depth a61638b7",
]

START = """#!/bin/sh
set -e
export HOME=/root XENVIRONMENT=/etc/X11/Xresources
cd /desktop-tests
grep 'C33 direct scanout' /tmp/Xorg.0.log
x=$(pidof Xorg)
test -n "$x"
"""
PAINT = """
./pix-bench --glyphs
./pix-bench --kerned
./pix-bench --windows
./render-glyphs "$x"
./xft-bench
./shm-bench
"""
SESSION = """
/etc/X11/session & wm=$!
stop_session() {
    kill -TERM "$wm" 2>/dev/null || :
    wait "$wm" 2>/dev/null || :
}
trap stop_session EXIT
n=0
until ./window-check --desktop >/tmp/windows 2>&1 && pidof xclock >/dev/null &&
      ./window-check --background >>/tmp/windows 2>&1; do
    n=$((n+1))
    test "$n" -lt 120 || { cat /tmp/windows; tail /tmp/session.log; exit 1; }
    sleep 1
done
cat /tmp/windows
sleep 2
kill -0 "$wm"
"""


def script(selected, frames):
    lines = [START]
    if "paint" in selected:
        lines.append(PAINT)
    if "gears" in selected:
        lines.extend(["./glx-shm", f"glxgears -geometry 400x400 -benchmark -frames {frames}"])
    if selected.intersection(MANAGED):
        lines.append(SESSION)
    if "drag" in selected:
        lines.append("./drag-bench 125 --trace")
    for test, flag in BROWSER.items():
        if test in selected:
            lines.append(f"echo DILLO {test}")
            lines.append(f'./browser-bench /usr/bin/dillo file:///desktop-tests/page.html "$x" {flag}')
    lines.append("echo DESKTOP PASS")
    return "\n".join(lines) + "\n"


def summarize(text, selected, frames):
    lines = text.splitlines()
    if "DESKTOP PASS" not in lines:
        sys.exit("The guest didn't finish the desktop tests")
    if selected.intersection(MANAGED):
        if "X11 BACKGROUND 1024x768 depth 16 pixels=2aa52dc5" not in lines:
            sys.exit("The Fluxbox background didn't match the KV260 RGB565 gradient")
    if "gears" in selected:
        poses = [s for s in lines if s.startswith("GEARS angle ")]
        if (poses != POSES or "GEARS 400x400 RGB 8/8/8 depth 16" not in lines
                or not re.search(rf"^GEARS {frames} frames in ", text, re.M)):
            sys.exit("Unexpected Gears viewport, pose hashes or frame count")
        print("Gears color and depth matched all four poses.")
    samples = {}
    if "browser-drag" in selected and "Dillo drag viewport matched" not in lines:
        sys.exit("The browser drag test didn't restore the viewport")
    load = "load"
    for line in lines:
        if line.startswith("DILLO "):
            load = line[6:] + " load"
        match = re.match(r"([-a-z]+) paint=(\d+) us cpu=(\d+) us xorg=(\d+) us pixels=", line)
        if not match:
            continue
        action, paint, cpu, xorg = match.groups()
        if action == "load":
            action = load
        samples.setdefault(action, []).append((int(paint), int(cpu), int(xorg)))
    if samples:
        print("Dillo median (ms)   samples    paint   client     Xorg")
        for action, rows in samples.items():
            values = [statistics.median(column) / 1000 for column in zip(*rows)]
            print(f"{action:19} {len(rows):7} " + " ".join(f"{v:8.2f}" for v in values))


def main():
    ap = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    ap.add_argument("--tests", type=Path, default=ARTIFACTS / "x11-tests",
                    help="directory from linux/x11/build.sh")
    ap.add_argument("--only", action="append", choices=WORKLOADS)
    ap.add_argument("--comments", type=int, default=32)
    ap.add_argument("--frames", type=int, default=12)
    args, options = ap.parse_known_args()
    if args.comments < 1 or args.frames < 1:
        ap.error("--comments and --frames must be positive")
    selected = set(args.only or WORKLOADS)
    runner = Path(__file__).with_name("guest-run.py")
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        console = tmp / "inittab"
        console.write_text("::sysinit:/etc/init.d/rcS\nttyEP0::respawn:-/bin/sh\n")
        client = tmp / "client"
        client.write_text(script(selected, args.frames))
        install = [f"{console}:/etc/inittab", f"{args.tests}:/desktop-tests",
                   f"{client}:/desktop-tests/client"]
        if selected.intersection(BROWSER):
            page = tmp / "page.html"
            with page.open("wb") as output:
                subprocess.run([sys.executable, ROOT / "linux/x11/browser-page.py",
                                str(args.comments)], stdout=output, check=True)
            install.append(f"{page}:/desktop-tests/page.html")
        command = [sys.executable, runner, *options, "--fast-poweroff"]
        for pair in install:
            command.extend(["--install", pair])
        command.extend(["cat /proc/cpuinfo", "ifconfig lo 127.0.0.1 up",
                        "startx sh /desktop-tests/client 2>/tmp/desktop.err || "
                        "{ tail /tmp/desktop.err; tail /tmp/Xorg.log; false; }"])
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, text=True, errors="replace")
        lines = []
        for line in proc.stdout:
            print(line, end="", flush=True)
            lines.append(line)
        if proc.wait():
            return proc.returncode
    summarize("".join(lines), selected, args.frames)
    return 0


if __name__ == "__main__":
    sys.exit(main())
