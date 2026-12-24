#!/usr/bin/env python3
"""Run linux/x11/run.py's X test on the extended core: Xorg through simpledrm
with the virtio keyboard and mouse, in wremu-kv260 -x, or on the RTL core in
kv260/build/wremu-kv260-rtl with --core-time. Use kv260/build/linux-test
to include the fabric's caches, PS DDR and AXI transactions.

    x11-test.py [--disk IMAGE] [--tests DIR] [--kernel VMLINUX] [--dtb DTB]
                [--emulator PROGRAM] [--core-time] [--screenshot FILE]
                [--ram MIB] [--write-through] [--drm-bench] [--present] [--direct]
                [--compose] [--fast-poweroff] [--timeout SECONDS]

With --drm-bench, run DIR/drm-bench in a console-only guest. Capture
the scanout before the guest closes the device and verify every RGB565
pixel through the screenshot FIFO. Add --direct to test the KV260
scanout object, or use --direct alone to require direct scanout in Xorg.
Use --drm-bench --present for the matching shadow-buffer drawing times.

IMAGE is the MMU world's root image (linux/buildroot/kv260-mmu.fragment),
and DIR holds pty-check and window-check from linux/x11/build.sh, built with
C33_LINUX_TARGET=c33mmu-linux-musl. The image is copied, the programs and
the guest's test script are written into the copy with debugfs, and the copy
is booted with -x and a control FIFO for input and the screenshot. The test
passes when:

- xterm runs pty-check on a PTY, and window-check finds xterm and xeyes
  side by side, the 5x8 glyphs drawn and the shell waiting for input;
- the session's processes exit with it;
- the default session starts, the Fluxbox desktop in /etc/X11;
- with --compose, Shift+Menu starts UTF-8 input via the local Xlib method;
- "touch /k" and Enter, typed on the virtio keyboard with the pointer on
  the desktop's xterm, create /k;
- xeyes' pupils move when the virtio mouse moves the pointer;
- the scanout shows the default blue gradient beside the windows;
- the guest powers off through the syscon register.
"""
import argparse
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
PROMPT = b"/ # "
TIMEOUT = 1800
E2FSPROGS = ["", "/opt/homebrew/opt/e2fsprogs/sbin/"]

# Linux input event numbers (linux/input-event-codes.h).
EV_SYN, EV_KEY, EV_REL = 0, 1, 2
REL_X, REL_Y = 0, 1
BTN_LEFT = 0x110
KEYS = {"t": 20, "o": 24, "u": 22, "c": 46, "h": 35, " ": 57, "/": 53,
        "k": 37, "\n": 28}

# xterm and xeyes side by side, as in linux/x11/run.py.
XTEST = """#!/bin/sh
xeyes -geometry 64x48+172+0 &
WR_XTERM_INITIAL_COMMAND=/mnt/sd/xpty.bin xterm -fn 5x8 -geometry 32x22+0+0 -T sh &
exec twm -f /usr/share/X11/twm/wikireader.twmrc
"""

# The guest's side. Each wait polls for a condition, with a limit, and
# tests it inside the loop: BusyBox's shell applies set -e to a failing
# while condition. The host side moves the pointer onto the xterm after
# "X READY FOR POINTER", types after "X READY FOR KEYS", which is printed
# once the focus is on the xterm, and moves the pointer away after "X READY
# FOR MOUSE".
XRUN = """#!/bin/sh
set -e
startx sh /mnt/sd/xtest.sh >/mnt/sd/x11.log 2>&1 &
session=$!
n=0
while :; do
    if grep -q 'XTERM PTY PASS' /mnt/sd/xterm.txt 2>/dev/null; then
        if DISPLAY=:0 /mnt/sd/xwin.bin --shell >/mnt/sd/xwin.txt 2>&1; then break; fi
    fi
    n=$((n + 1))
    [ "$n" -lt 120 ] || { echo XTERM FAIL; cat /mnt/sd/xterm.txt /mnt/sd/xwin.txt /mnt/sd/x11.log /tmp/Xorg.log /tmp/Xorg.0.log; exit 1; }
    sleep 1
done
echo XTERM INTERACTIVE PTY PASS
cat /mnt/sd/xterm.txt /mnt/sd/xwin.txt
killall twm
wait "$session"
n=0
while :; do
    pidof xterm xeyes Xorg >/dev/null || break
    n=$((n + 1))
    [ "$n" -lt 10 ] || { echo XTERM CLEANUP FAIL; ps; exit 1; }
    sleep 1
done
echo XTERM CLEANUP PASS
startx >/mnt/sd/xdemo.log 2>&1 &
n=0
while :; do
    if DISPLAY=:0 /mnt/sd/xwin.bin --desktop >/mnt/sd/xdemo.txt 2>&1; then break; fi
    n=$((n + 1))
    [ "$n" -lt 120 ] || { echo XTERM DEMO FAIL; cat /mnt/sd/xdemo.txt /mnt/sd/xdemo.log /tmp/Xorg.log /tmp/Xorg.0.log; exit 1; }
    sleep 1
done
cat /mnt/sd/xdemo.txt
echo XTERM DEMO PASS
echo X READY FOR POINTER
n=0
while :; do
    DISPLAY=:0 /mnt/sd/xwin.bin --pointer >/mnt/sd/xpointer.txt
    ! grep -q 'FOCUS XTerm' /mnt/sd/xpointer.txt || break
    n=$((n + 1))
    [ "$n" -lt 60 ] || { echo XKEYBOARD FAIL: the xterm did not get the focus; cat /mnt/sd/xpointer.txt; exit 1; }
    sleep 1
done
cat /mnt/sd/xpointer.txt
echo X READY FOR KEYS
n=0
while :; do
    [ ! -e /k ] || break
    n=$((n + 1))
    [ "$n" -lt 120 ] || { echo XKEYBOARD FAIL: nothing typed; exit 1; }
    sleep 1
done
rm /k
echo XKEYBOARD PASS
DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/mnt/sd/xeyes0.txt
echo X READY FOR MOUSE
n=0
while :; do
    DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/mnt/sd/xeyes1.txt
    if grep -q 'XEYES IMAGE' /mnt/sd/xeyes1.txt && ! cmp -s /mnt/sd/xeyes0.txt /mnt/sd/xeyes1.txt; then break; fi
    n=$((n + 1))
    [ "$n" -lt 60 ] || { echo XEYES FAIL: the pupils did not follow the pointer; cat /mnt/sd/xeyes0.txt /mnt/sd/xeyes1.txt; exit 1; }
    sleep 1
done
cat /mnt/sd/xeyes0.txt /mnt/sd/xeyes1.txt
echo XEYES PASS
"""

MARKERS = ("XTERM INTERACTIVE PTY PASS", "XTERM SHELL PASS", "XTERM CLEANUP PASS",
           "XTERM DEMO PASS", "XKEYBOARD PASS", "XEYES PASS")


def e2fsprogs(tool):
    for prefix in E2FSPROGS:
        if shutil.which(prefix + tool):
            return prefix + tool
    sys.exit(f"x11-test: {tool} (e2fsprogs) is needed to install the test")


def install(disk, tests, work, drm_bench, direct, compose=False):
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"x11-test: e2fsck failed with status {fsck.returncode}")
    if drm_bench:
        files = {"drm-bench": tests / "drm-bench"}
    else:
        Path(work, "xtest.sh").write_text(XTEST)
        script = XRUN
        if compose:
            script += "\nLANG=C.UTF-8 DISPLAY=:0 /mnt/sd/compose-check\n"
        if direct:
            script += "\ngrep 'C33 direct scanout 1024x768, pitch 2048' /tmp/Xorg.0.log\n"
        Path(work, "xrun.sh").write_text(script)
        files = {"xpty.bin": tests / "pty-check", "xwin.bin": tests / "window-check",
                 "xtest.sh": Path(work, "xtest.sh"), "xrun.sh": Path(work, "xrun.sh")}
        if compose:
            files["compose-check"] = tests / "compose-check"
    commands = ""
    for name, source in files.items():
        if not source.is_file():
            sys.exit(f"x11-test: {source} is missing; run linux/x11/build.sh")
        guest = f"/mnt/sd/{name}"
        commands += (f"rm {guest}\nwrite {source} {guest}\n"
                     f"set_inode_field {guest} mode 0100755\n")
    subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                   input=commands.encode(), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def check_scanout(path, *, drm_bench):
    """Check the desktop background or the full frame from drm-bench.c."""
    width, height = 1024, 768
    header = b"P6\n1024 768\n255\n"
    try:
        data = path.read_bytes()
    except OSError as e:
        print(f"x11-test: {e}", file=sys.stderr)
        return False
    if not data.startswith(header) or len(data) != len(header) + 3 * width * height:
        print("x11-test: invalid 1024x768 PPM", file=sys.stderr)
        return False

    # Convert the guest's RGB565 values to the screenshot's 8-bit channels.
    def rgb(value):
        r, g, b = value >> 11, (value >> 5) & 63, value & 31
        return bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))

    if not drm_bench:
        # The left margin stays clear of the default windows and the pointer.
        # Sample the stock Fluxbox gradient above the toolbar. A failed
        # fbsetroot leaves Xorg's grey weave even when all clients work.
        samples = ((8, 0x1989), (192, 0x2a4c), (384, 0x3b0f),
                   (576, 0x4bd3), (724, 0x5475))
        for y, value in samples:
            pos = len(header) + 3 * (width * y + 8)
            pixel = data[pos:pos+3]
            if pixel != rgb(value):
                print(f"x11-test: desktop background at (8,{y}) is #{pixel.hex()}, "
                      f"expected #{rgb(value).hex()}", file=sys.stderr)
                return False
        return True

    colors = [rgb(i) for i in range(65536)]
    for y in range(height):
        for x in range(width):
            # The second damage rectangle starts one pixel to the right.
            value = (37 * x + 0x53f * y) & 65535
            if 80 <= y < 176 and 64 <= x < 321:
                value = 0xa5a5 if x == 64 else 0x5a5a
            pos = len(header) + 3 * (width * y + x)
            if data[pos:pos+3] != colors[value]:
                print(f"x11-test: scanout mismatch at ({x},{y}), "
                      f"expected RGB565 {value:#06x}", file=sys.stderr)
                return False
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--disk", default=ARTIFACTS / "linux.img",
                    help="the MMU world's ext4 image; a copy is booted")
    ap.add_argument("--tests", type=Path, default=ARTIFACTS / "x11-tests")
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260",
                    help="wremu-kv260, kv260/build/wremu-kv260-rtl for the "
                    "RTL core or kv260/build/linux-test for the full fabric")
    ap.add_argument("--ram", type=int, help="guest MiB for wremu-kv260 or linux-test")
    ap.add_argument("--write-through", action="store_true",
                    help="use linux-test's write-through framebuffer")
    ap.add_argument("--drm-bench", action="store_true",
                    help="measure and verify full and partial simpledrm updates without X")
    ap.add_argument("--direct", action="store_true",
                    help="require the C33 direct scanout path in Xorg or drm-bench")
    ap.add_argument("--compose", action="store_true",
                    help="check Shift+Menu and UTF-8 text input in Xorg")
    ap.add_argument("--present", action="store_true",
                    help="include copying from a pixmap in the DRM timings")
    ap.add_argument("--fast-poweroff", action="store_true",
                    help="skip init shutdown in the temporary guest after the tests")
    ap.add_argument("--core-time", action="store_true",
                    help="pass -c: the timers count core clocks")
    ap.add_argument("--screenshot", type=Path, default=ARTIFACTS / "x11-screen.ppm",
                    help="the framebuffer at the end of the test, as a PPM")
    ap.add_argument("--timeout", type=int, default=TIMEOUT,
                    help="seconds for the whole run")
    args = ap.parse_args()
    if args.present and not args.drm_bench:
        ap.error("--present requires --drm-bench")
    if args.compose and args.drm_bench:
        ap.error("--compose requires the X desktop")

    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        install(disk, args.tests, work, args.drm_bench, args.direct, args.compose)
        fifo = Path(work, "control")
        os.mkfifo(fifo)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-c"] if args.core_time else []) +
            (["-m", str(args.ram)] if args.ram is not None else []) +
            (["-w"] if args.write_through else []) +
            ["-k", str(args.kernel), "-d", str(args.dtb),
             "-b", str(disk), "-i", str(fifo)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        # A simulator that exits before opening the FIFO mustn't leave
        # the test blocked here outside the timeout.
        control = os.fdopen(os.open(fifo, os.O_RDWR), "w")
        out = b""
        deadline = time.monotonic() + args.timeout

        def until(marker):
            nonlocal out
            pattern = re.compile(marker)
            while not pattern.search(out):
                left = deadline - time.monotonic()
                # Drain the last status line even if the simulator has
                # already exited. EOF on its output pipe ends the wait.
                if left <= 0:
                    return False
                ready, _, _ = select.select([emu.stdout], [], [], left)
                if ready:
                    chunk = os.read(emu.stdout.fileno(), 65536)
                    if not chunk:
                        return False
                    sys.stdout.buffer.write(chunk)
                    sys.stdout.flush()
                    out += chunk
            return True

        def send(line):
            if emu.poll() is None:
                emu.stdin.write(line.encode() + b"\n")
                emu.stdin.flush()

        def events(device, *triples):
            control.write("".join(f"{device} {t} {c} {v}\n" for t, c, v in triples))
            control.flush()

        def move(dx, dy):
            events("m", (EV_REL, REL_X, dx), (EV_REL, REL_Y, dy), (EV_SYN, 0, 0))

        def acknowledged(command):
            # Both machines acknowledge each control line on stderr.
            return until(re.escape(f"kv260: control: {command}").encode())

        def type_text(text):
            for ch in text:
                code = KEYS[ch]
                events("k", (EV_KEY, code, 1), (EV_SYN, 0, 0))
                events("k", (EV_KEY, code, 0), (EV_SYN, 0, 0))
            return acknowledged(f"k {EV_SYN} 0 0")

        def screenshot():
            control.write(f"s {args.screenshot}\n")
            control.flush()
            return (acknowledged(f"saved {args.screenshot}") and
                    check_scanout(args.screenshot, drm_bench=args.drm_bench))

        ok = until(PROMPT)
        if ok and args.drm_bench:
            mode = " --direct" if args.direct else (" --present" if args.present else "")
            send(f"/mnt/sd/drm-bench --wait{mode}; echo drm-status=$?")
            ok = until(rb"drm-bench ready|drm-status=\d") and b"drm-bench ready" in out
            if ok:
                ok = screenshot()
                send("")  # Release getchar even if the screenshot failed.
                ok = until(rb"drm-status=\d") and b"drm-status=0" in out and ok
        elif ok:
            # A digit after the equals sign distinguishes the result from its echo.
            send("sh /mnt/sd/xrun.sh; echo xrun-status=$?")
            ok = until(rb"\nX READY FOR POINTER|xrun-status=\d")
            ok = ok and not re.search(rb"xrun-status=\d", out)
            if ok:
                # The pointer into the corner, then onto the xterm's text below
                # the title bar, and a click, which sets the keyboard focus.
                for _ in range(8):
                    move(-200, -200)
                for _ in range(8):
                    move(10, 12)
                for value in (1, 0):
                    events("m", (EV_KEY, BTN_LEFT, value), (EV_SYN, 0, 0))
                ok = until(rb"\nX READY FOR KEYS|xrun-status=\d")
                ok = ok and not re.search(rb"xrun-status=\d", out)
                ok = ok and type_text("touch /k\n")
                ok = ok and until(rb"\nX READY FOR MOUSE|xrun-status=\d")
                ok = ok and b"X READY FOR MOUSE" in out
            if ok:
                for _ in range(6):
                    move(60, 40)
                ok = until(rb"xrun-status=\d")
                ok = ok and b"xrun-status=0" in out
            if ok:
                ok = screenshot()
        text = out.decode(errors="replace").replace("\r", "")
        missing = [] if args.drm_bench else [m for m in MARKERS if m not in text]
        send("poweroff -f" if args.fast_poweroff else "poweroff")
        powered_off = until(rb"kv260: stopped \(power off\)|"
                            rb"linux-test: stopped \(power off\) after \d+ clocks, 0 AXI errors")
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        control.close()
        powered_off = powered_off and emu.returncode == 0

    if ok and not missing and powered_off:
        if args.drm_bench:
            print("\nKV260 simpledrm test passed: all 786432 pixels matched.")
            return 0
        print("\nKV260 X test passed: xterm on a PTY with 5x8 glyphs beside xeyes, "
              "session cleanup, the default desktop with its blue gradient, "
              "the virtio keyboard typed \"touch /k\" into the desktop's xterm, "
              "and xeyes followed the virtio mouse.")
        print(f"Screenshot: {args.screenshot}")
        return 0
    if missing:
        print(f"\nmissing: {', '.join(missing)}", file=sys.stderr)
    test = "simpledrm" if args.drm_bench else "X"
    print(f"\nKV260 {test} test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
