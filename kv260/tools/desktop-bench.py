#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot a disposable C33 desktop and measure its X11 applications.

Pass guest-run.py options such as --disk, --ram, --emulator and --timeout.
Use --core-time in simulation. Add --mapped --write-through for linux-test.
Repeat --only to combine workloads in one boot. Xorg starts with direct
scanout, then Fluxbox starts for the tests that need window management.
Use --virtio-mouse to replay the drags through the guest input driver.
"""
import argparse
import os
import re
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
BROWSER = {"browser": "--discussion", "typing": "--typing",
           "browser-drag": "--drag ./drag-bench", "gallery": "--gallery"}
MANAGED = ("drag", *BROWSER)
WORKLOADS = ("paint", "clip", "gears", "terminal", *MANAGED)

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
./pix-bench --edges
./render-glyphs "$x"
./xft-bench
./shm-bench
"""
TERMINAL = """
report=$(mktemp -d)/term.log
status=0
LANG=C.UTF-8 xterm -geometry 88x30+36+44 -e "$PWD/term-bench" "$x" "$report" || status=$?
cat "$report"
test "$status" -eq 0 && grep -q '^XTERM BENCH PASS$' "$report" || exit 1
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


def script(selected, frames, virtio=False):
    lines = [START]
    if "paint" in selected:
        lines.append(PAINT)
    if "clip" in selected:
        lines.append('./shape-bench "$x"')
    if "gears" in selected:
        lines.extend(["./glx-shm", f"glxgears -geometry 400x400 -benchmark -frames {frames}"])
    if "terminal" in selected:
        lines.append(TERMINAL)
    if selected.intersection(MANAGED):
        lines.append(SESSION)
    if "drag" in selected:
        lines.append("./drag-bench 125 --trace")
    for test, flag in BROWSER.items():
        if test in selected:
            lines.append(f"echo DILLO {test}")
            page = "gallery.html" if test == "gallery" else "page.html"
            lines.append(f'./browser-bench /usr/bin/dillo file:///desktop-tests/{page} "$x" {flag}')
    lines.append("echo DESKTOP PASS")
    result = "\n".join(lines) + "\n"
    return result.replace("./drag-bench", "./mouse-drag") if virtio else result


def drag_reports(hz, step):
    """Replay the XTEST trajectory as relative mouse reports in machine time."""
    def report(event, code, value):
        return f"m {event} {code} {value}\nm 0 0 0\n"

    commands = [report(1, 272, 1), "d 70000\n", report(2, 0, 3), "d 100000\n"]
    at = 0
    for i in range(100):
        deadline = 1000000 * (i + 1) // hz
        commands.extend([f"d {deadline - at}\n", report(2, 0, step if i % 40 < 20 else -step)])
        at = deadline
    commands.append(report(1, 272, 0))
    return "".join(commands).encode()


def summarize(text, selected, frames, virtio=False, hd=False):
    lines = text.splitlines()
    if "DESKTOP PASS" not in lines:
        sys.exit("The guest didn't finish the desktop tests")
    if hd and "C33 direct scanout 1920x1080, pitch 3840" not in text:
        sys.exit("Xorg didn't select 1080p direct scanout")
    if "terminal" in selected and "XTERM BENCH PASS" not in lines:
        sys.exit("Missing terminal checks")
    if virtio:
        expected = int("drag" in selected) + 2 * int("browser-drag" in selected)
        if sum(line.startswith("Virtio mouse 101 motions,") for line in lines) != expected:
            sys.exit("Missing virtio mouse reports")
        if re.search(r"^position \d+ .*\b(?:at|gap)=-", text, re.M):
            sys.exit("The drag trace includes a position before its timing interval")
    if selected.intersection(MANAGED):
        background = "1920x1080 depth 16 pixels=31094045" if hd else "1024x768 depth 16 pixels=2aa52dc5"
        if f"X11 BACKGROUND {background}" not in lines:
            sys.exit("The Fluxbox background didn't match the KV260 RGB565 gradient")
    if "clip" in selected and "CLIP PASS" not in lines:
        sys.exit("Missing clipping checks")
    if "gears" in selected:
        if any(f"GLX {test} PASS" not in lines for test in ("READ", "COPY", "DEPTH")):
            sys.exit("Missing GLX depth, readback or copy checks")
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
        match = re.match(r"([-a-z0-9]+) paint=(\d+) us cpu=(\d+) us xorg=(\d+) us pixels=", line)
        if not match:
            continue
        action, paint, cpu, xorg = match.groups()
        if action == "load":
            action = load
        elif load == "gallery load":
            # Group the three Page Downs at each width.
            action = "gallery " + re.sub(r"^(down-\d+)-\d+$", r"\1", action)
        samples.setdefault(action, []).append((int(paint), int(cpu), int(xorg)))
    # A profiling build that exits after the initial paint can return
    # success without measuring any of the requested interactions.
    expected = {f"{test} load": 1 for test in BROWSER if test in selected}
    if "browser" in selected:
        expected.update({"page-down": 3, "home": 4, "wheel-down": 3, "wheel-up": 3, "end": 1})
    if "typing" in selected:
        expected.update({"replace": 1, "type": 32, "erase": 32})
    for action, count in expected.items():
        actual = len(samples.get(action, ()))
        if actual != count:
            sys.exit(f"Expected {count} Dillo {action} measurements, got {actual}")
    if "gallery" in selected and any(len(samples.get(f"gallery down-{w}", ())) != 3
                                     for w in (400, 703, 581, 858)):
        sys.exit("Missing gallery scroll measurements")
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
    ap.add_argument("--hd", action="store_true",
                    help="run at the board's 1920x1080 resolution")
    ap.add_argument("--virtio-mouse", action="store_true",
                    help="replay drags through virtio-input and libinput")
    args, options = ap.parse_known_args()
    if args.comments < 1 or args.frames < 1:
        ap.error("--comments and --frames must be positive")
    selected = set(args.only or WORKLOADS)
    if args.virtio_mouse and not selected.intersection(("drag", "browser-drag")):
        ap.error("--virtio-mouse needs a drag test")
    runner = Path(__file__).with_name("guest-run.py")
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        console = tmp / "inittab"
        console.write_text("::sysinit:/etc/init.d/rcS\nttyEP0::respawn:-/bin/sh\n")
        client = tmp / "client"
        client.write_text(script(selected, args.frames, args.virtio_mouse))
        install = [f"{console}:/etc/inittab", f"{args.tests}:/desktop-tests",
                   f"{client}:/desktop-tests/client"]
        pages = {}
        if selected.intersection(BROWSER.keys() - {"gallery"}):
            pages["page.html"] = [str(args.comments)]
        if "gallery" in selected:
            pages["gallery.html"] = ["--gallery", "22"]
        for name, arguments in pages.items():
            page = tmp / name
            with page.open("wb") as output:
                subprocess.run([sys.executable, ROOT / "linux/x11/browser-page.py",
                                *arguments], stdout=output, check=True)
            install.append(f"{page}:/desktop-tests/{name}")
        command = [sys.executable, runner, *options, "--fast-poweroff"]
        if args.hd:
            command.append("--hd")
        if args.virtio_mouse:
            wrapper = tmp / "mouse-drag"
            wrapper.write_text('#!/bin/sh\nexec ./drag-bench "$@" --virtio\n')
            install.append(f"{wrapper}:/desktop-tests/mouse-drag")
            fifo = tmp / "control"
            os.mkfifo(fifo)
            command.extend(["--control", fifo])
        for pair in install:
            command.extend(["--install", pair])
        command.extend(["cat /proc/cpuinfo", "ifconfig lo 127.0.0.1 up",
                        "startx sh /desktop-tests/client 2>/tmp/desktop.err || "
                        "{ tail /tmp/desktop.err; tail /tmp/Xorg.log; false; }"])
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, text=True, errors="replace")
        lines = []
        for line in proc.stdout:
            if args.virtio_mouse:
                match = re.fullmatch(r"VIRTIO DRAG (60|125) (-?7)", line.strip())
                if match:
                    reports = drag_reports(*map(int, match.groups()))
                    # Don't block the console reader if the simulator exits.
                    try:
                        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
                        with os.fdopen(fd, "wb", buffering=0) as stream:
                            if stream.write(reports) != len(reports):
                                raise OSError("short write to control FIFO")
                    except OSError as error:
                        print(f"Mouse replay failed, {error}", file=sys.stderr)
                if line.startswith("kv260: control: m "):
                    continue
            print(line, end="", flush=True)
            lines.append(line)
        if proc.wait():
            return proc.returncode
    summarize("".join(lines), selected, args.frames, args.virtio_mouse, args.hd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
