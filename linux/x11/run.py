#!/usr/bin/env python3
"""Exercise real xterm PTYs and the default xeyes desktop through Grifo."""
import argparse
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def onechipbook(out, fat, files):
    """Boot the PS/2 board model, then check the X server and the VGA mode."""
    files["xrun.sh"] = b"""#!/bin/sh
stty size
exec >/dev/ttyEP0 2>&1
cat /sys/class/drm/card0-*/modes
WR_XTERM_INITIAL_COMMAND="uname -a; stty size; free; ls /; dmesg | tail -12" startx >/tmp/session.log 2>&1 &
session=$!
while kill -0 "$session" 2>/dev/null; do
    if pidof twm >/dev/null && DISPLAY=:0 /mnt/sd/xwin.bin --native 1024x768; then
        sleep 1
        echo X11-READY
        break
    fi
    sleep 2
done
cat /tmp/session.log /tmp/Xorg.log /tmp/Xorg.0.log
"""
    card = out / "card.img"
    fat.make_image(card, files, 64)
    rtl = ROOT / "rtl"
    subprocess.run(["make", "build/onechipbook12/test", "build/onechipbook12/epcs-boot.hex",
                    "build/primer-stock/boot.hex", "build/primer-stock/ram.hex",
                    f"FLASH={ROOT / 'samo-lib/mbr/flash.rom'}"], cwd=rtl, check=True)
    log = out / "boot.log"
    with log.open("w") as stream:
        subprocess.run(["build/onechipbook12/test", "--run", "2600000000",
                        "--keys-after", "C33 console: prompt up",
                        "--keys", "sh /mnt/sd/xrun.sh{enter}", "--until", "X11-READY",
                        card, out / "guest.pgm", out / "screen.pgm"],
                       cwd=rtl, stdout=stream, stderr=subprocess.STDOUT, check=True)
    text = log.read_text(errors="replace").replace("\r", "")
    for marker in ("48 85", "switched to 1024x768", "X11 screen 1024x768 depth 1",
                   "X11 WINDOWS PASS", "X11-READY", "last shows an image"):
        if marker not in text:
            raise SystemExit(f"Missing {marker}, see {log}")
    print(f"OneChipBook 85×48 console and 1024×768 X11 passed, see {out / 'screen.pgm'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--onechipbook", action="store_true", help="use the OneChipBook RTL model")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--clients", type=Path, default=ROOT / "linux/artifacts/x11-tests",
                        help="test programs built by linux/x11/build.sh")
    parser.add_argument("--kernel", type=Path, default=ROOT / "linux/artifacts/linux.app")
    parser.add_argument("--rootfs", type=Path, default=ROOT / "linux/artifacts/linux.img")
    args = parser.parse_args()
    name = "x11-onechipbook" if args.onechipbook else "x11-run"
    out = (args.output or ROOT / "linux/artifacts" / name).resolve()
    out.mkdir(parents=True, exist_ok=True)
    spec = importlib.util.spec_from_file_location("wr_app", ROOT / "linux/app-test.py")
    app = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(app)
    fat = app.load_fat_helper(ROOT)
    files = {name: app.require(path).read_bytes() for name, path in {
        "kernel.elf": ROOT / "samo-lib/grifo/grifo.elf",
        "init.app": ROOT / "samo-lib/grifo/applications/init/init.app",
        "linux.app": args.kernel,
        "linux.img": args.rootfs,
        "linux.ico": ROOT / "linux/artifacts/linux.ico",
        "xpty.bin": args.clients / "pty-check",
        "xwin.bin": args.clients / "window-check",
    }.items()}
    files["init.ini"] = b"linux.ico : linux.app loglevel=7 wr.blank=0\n"
    if args.onechipbook:
        return onechipbook(out, fat, files)
    files["xtest.sh"] = b"""#!/bin/sh
xeyes -geometry 64x48+172+0 &
WR_XTERM_INITIAL_COMMAND=/mnt/sd/xpty.bin xterm -fn 5x8 -geometry 32x22+0+0 -T sh &
exec twm -f /usr/share/X11/twm/wikireader.twmrc
"""
    files["xrun.sh"] = b"""#!/bin/sh
set -e
startx sh /mnt/sd/xtest.sh >/mnt/sd/x11.log 2>&1 &
session=$!
n=0
while :; do
    if grep -q 'XTERM PTY PASS' /mnt/sd/xterm.txt 2>/dev/null; then
        if DISPLAY=:0 /mnt/sd/xwin.bin --shell >/mnt/sd/xwin.txt 2>&1; then break; fi
    fi
    n=$((n + 1))
    [ "$n" -lt 60 ] || { cat /mnt/sd/xterm.txt /mnt/sd/x11.log /tmp/Xorg.log /tmp/Xorg.0.log; exit 1; }
    sleep 1
done
echo XTERM INTERACTIVE PTY PASS
cat /mnt/sd/xterm.txt /mnt/sd/xwin.txt
killall twm
wait "$session"
sleep 1
if pidof xterm xeyes Xorg >/dev/null; then
    echo XTERM CLEANUP FAIL
    ps
    exit 1
fi
echo XTERM CLEANUP PASS
startx >/mnt/sd/xdemo.log 2>&1 &
n=0
while :; do
    if DISPLAY=:0 /mnt/sd/xwin.bin >/mnt/sd/xdemo.txt 2>&1; then break; fi
    n=$((n + 1))
    [ "$n" -lt 60 ] || { cat /mnt/sd/xdemo.log /tmp/Xorg.log /tmp/Xorg.0.log; exit 1; }
    sleep 1
done
sleep 1
cat /mnt/sd/xdemo.txt
echo XTERM DEMO PASS
# The demo's xterm starts the on-screen keyboard aimed at itself; the taps
# run.py schedules type "touch /k" on it, the slash from its 123 page.
n=0
while :; do
    if pidof xvkbd >/dev/null; then break; fi
    n=$((n + 1))
    [ "$n" -lt 120 ] || { echo XKEYBOARD FAIL: not running; exit 1; }
    sleep 1
done
echo XKEYBOARD READY
DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/mnt/sd/xeyes0.txt
n=0
while :; do
    if [ -e /k ]; then break; fi
    n=$((n + 1))
    [ "$n" -lt 600 ] || { echo XKEYBOARD FAIL: nothing typed; cat /tmp/xkeyboard.log; exit 1; }
    sleep 1
done
rm /k
echo XKEYBOARD PASS
# The taps that typed it moved the pointer, so the pupils have moved since
# the keyboard came up.
DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/mnt/sd/xeyes1.txt
cat /mnt/sd/xeyes0.txt /mnt/sd/xeyes1.txt
if grep -q 'XEYES IMAGE' /mnt/sd/xeyes1.txt && ! cmp -s /mnt/sd/xeyes0.txt /mnt/sd/xeyes1.txt; then
    echo XEYES PASS
else
    echo XEYES FAIL: the pupils did not follow the taps
fi
"""
    fat.make_image(out / "card.img", files, 64)
    (out / "flash.rom").unlink(missing_ok=True)
    subprocess.run([sys.executable, str(ROOT / "samo-lib/mbr/make-flash.py"),
                    str(out / "flash.rom")], check=True, stdout=subprocess.DEVNULL)
    (out / "uart.in").write_text("sh /mnt/sd/xrun.sh\n")
    # "touch /k" and Enter on the keyboard, from cycle 5.6e9, after its window
    # is up (XKEYBOARD READY) on the script's second start of the server; the
    # script waits for the file however late the taps land.  Keys are 24
    # pixels a side from row 120.
    keys = {"t": (108, 131), "o": (204, 131), "u": (156, 131), "c": (84, 175),
            "h": (132, 153), "k": (180, 153), " ": (84, 197), "123": (36, 197),
            "/": (36, 153), "ABC": (36, 197), "\n": (204, 197)}
    taps = []
    first_tap = 5600000000
    for n, key in enumerate(["t", "o", "u", "c", "h", " ", "123", "/", "ABC", "k", "\n"]):
        x, y = keys[key]
        taps += ["-T", f"{x},{y},{first_tap + n * 60000000}"]
    with (out / "boot.log").open("w") as log:
        # WREMU_ARGS adds emulator options, a profile window for one.
        subprocess.run([str(ROOT / "emulator/wremu"), "-n", str(first_tap + 2400000000), *taps,
                        *os.environ.get("WREMU_ARGS", "").split(),
                        "-e", str(out / "flash.rom"), "-c", str(out / "card.img"),
                        "--uart-input", str(out / "uart.in"),
                        "--uart-start", "600000000", "--uart-gap", "200000"],
                       cwd=out, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=600, env=os.environ)
    for name in ("xterm.txt", "xshell.txt", "xwin.txt", "x11.log", "xdemo.txt", "xdemo.log"):
        data = fat.read_file(out / "card.img", name)
        if data is not None:
            (out / name).write_bytes(data)
    text = (out / "boot.log").read_text(errors="replace").replace("\r", "")
    for marker in ("XTERM INTERACTIVE PTY PASS", "XTERM SHELL PASS", "XTERM CLEANUP PASS", "XTERM DEMO PASS",
                   "XKEYBOARD PASS", "XEYES PASS"):
        if marker not in text:
            raise SystemExit(f"Missing {marker}; see {out / 'boot.log'}")
    if re.search(r"Kernel panic|C33 exception|XTERM .*FAIL|XKEYBOARD FAIL|XEYES FAIL", text):
        raise SystemExit(f"X11 regression failed; see {out / 'boot.log'}")
    assert (out / "xterm.txt").read_text().endswith("XTERM PTY PASS\n")
    print("Xterm passed: controlling PTY, foreground session, TERM/WINDOWID, geometry, UTF-8/wide/combining cursor report, live shell")
    print("X11 passed: Unicode 5x8 glyphs; xterm and xeyes side by side; session cleanup; default desktop")
    print("Keyboard passed: xvkbd typed \"touch /k\" into the demo's xterm, / from its 123 page")
    print("Eyes passed: xeyes' pupils followed the taps")
    print(f"Screenshot: {out / 'screen.pgm'}")


if __name__ == "__main__":
    main()
