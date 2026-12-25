#!/usr/bin/env python3
"""Install files in a copy of the ELF image and run commands on it in
wremu-kv260, linux-test or c33-linuxd. This supports test programs that qemu-c33
can't run, such as those that need robust futex lists or POSIX message
queue notification.

    guest-run.py [--disk IMAGE] [--grow MIB] [--install HOST:GUEST]...
                 [--kernel VMLINUX] [--dtb DTB] [--emulator PROGRAM] [--ram MIB] [--cpus N]
                 [--core-time] [--slirp | --tap TAP | --plain-tap TAP]
                 [--mapped] [--write-through] [--hd] [--control FIFO]
                 [--disk-mode inline|flush|worker]
                 [--fast-poweroff] [--timeout SECONDS] COMMAND...

--grow adds MIB mebibytes to the copy and its file system first. Each
--install writes a file, or a directory with every file under it,
to the guest path GUEST of the copy with debugfs, as mode 0755, making
the parent directories. The copy is booted with -x, each COMMAND runs in
the shell in turn, and its exit status is printed as
"guest-run: STATUS COMMAND". The guest powers off through the syscon
register at the end. The exit status is 0 when every command exits with
status 0 and the machine powers off cleanly. For linux-test and c33-linuxd,
the reported AXI error count must also be zero.

--core-time passes -c to a simulator so the guest timers count simulated
clocks. Use it for comparisons in wremu-kv260. The FPGA uses real time.

Use --mapped and --write-through with linux-test to exercise scattered
guest RAM and the visible framebuffer's write-through range.
--control passes an input and screenshot FIFO to either simulator.

--slirp passes -N to wremu-kv260 to enable its user-mode network.
--tap and --plain-tap use an existing Linux TAP with wremu or c33-linuxd.

--disk-mode selects the block worker policy on wremu-kv260 or c33-linuxd.
Use wall time to measure delays caused by the backing file.

--fast-poweroff uses BusyBox poweroff -f in the disposable guest. This
skips init's shutdown scripts and delays after command completion.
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
from pathlib import Path, PurePosixPath

from guest_image import install_files

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
PROMPT = b"/ # "


def install(disk, pairs, grow=0):
    files = {}
    for pair in pairs:
        host, _, guest = pair.partition(":")
        if not host or not guest:
            sys.exit(f"guest-run: expected HOST:GUEST, got {pair!r}")
        host, guest = Path(host), PurePosixPath("/") / guest
        if host.is_dir():
            files.update((guest / p.relative_to(host).as_posix(), (p, 0o755))
                         for p in sorted(host.rglob("*")) if p.is_file())
        else:
            files[guest] = (host, 0o755)
    install_files(disk, files, grow)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--disk", default=ARTIFACTS / "linux.img",
                    help="an ext4 system image; a copy is booted")
    ap.add_argument("--grow", type=int, metavar="MIB",
                    help="add MIB mebibytes to the copy's file system")
    ap.add_argument("--install", action="append", default=[],
                    metavar="HOST:GUEST")
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260")
    ap.add_argument("--cpus", choices=("1", "2", "4"),
                    help="C33 processors in wremu-kv260 (linux-test selects this at build time)")
    ap.add_argument("--disk-mode", choices=("inline", "flush", "worker"),
                    help="file I/O policy for wremu-kv260 or c33-linuxd")
    ap.add_argument("--ram", type=int, metavar="MIB", help="guest RAM size for wremu-kv260 or linux-test")
    ap.add_argument("--mapped", action="store_true",
                    help="use linux-test's scattered RAM blocks even at 2 GiB or less")
    ap.add_argument("--write-through", action="store_true",
                    help="use linux-test's write-through framebuffer")
    ap.add_argument("--hd", action="store_true",
                    help="match the board's 1920x1080 RGB565 display")
    ap.add_argument("--control", metavar="FIFO", help="simulator input and screenshot FIFO")
    ap.add_argument("--core-time", action="store_true",
                    help="count simulated clocks for guest time in wremu-kv260")
    net = ap.add_mutually_exclusive_group()
    net.add_argument("--slirp", action="store_true",
                     help="enable wremu-kv260's user-mode network")
    net.add_argument("--tap", help="attach to an existing Linux TAP")
    net.add_argument("--plain-tap", metavar="TAP", help="use ordinary TAP frames")
    ap.add_argument("--fast-poweroff", action="store_true",
                    help="skip init shutdown in the temporary guest after the commands")
    ap.add_argument("--timeout", type=int, default=1800,
                    help="seconds for the whole run")
    ap.add_argument("command", nargs="+")
    args = ap.parse_args()
    if args.grow is not None and args.grow < 0:
        ap.error("--grow must be nonnegative")

    statuses = [None] * len(args.command)
    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        install(disk, args.install, args.grow)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-c"] if args.core_time else []) +
            (["-p", args.cpus] if args.cpus else []) +
            (["-M"] if args.mapped else []) +
            (["-H"] if args.hd else []) +
            (["-w"] if args.write_through else []) +
            (["-i", args.control] if args.control else []) +
            (["-N"] if args.slirp else []) +
            (["-t", args.tap] if args.tap else []) +
            (["-T", args.plain_tap] if args.plain_tap else []) +
            (["-B", args.disk_mode] if args.disk_mode else []) +
            (["-m", str(args.ram)] if args.ram is not None else []) +
            ["-k", str(args.kernel),
             "-d", str(args.dtb), "-b", str(disk)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        out = b""
        deadline = time.monotonic() + args.timeout

        def until(marker):
            nonlocal out
            while not marker.search(out):
                left = deadline - time.monotonic()
                # A fast shutdown can leave the last status line in the pipe
                # after the simulator exits. Drain it through EOF.
                if left <= 0:
                    return None
                ready, _, _ = select.select([emu.stdout], [], [], left)
                if ready:
                    chunk = os.read(emu.stdout.fileno(), 65536)
                    if not chunk:
                        return None
                    sys.stdout.buffer.write(chunk)
                    sys.stdout.flush()
                    out += chunk
            return marker.search(out)

        def send(line):
            if emu.poll() is None:
                emu.stdin.write(line.encode() + b"\n")
                emu.stdin.flush()

        if until(re.compile(re.escape(PROMPT))):
            for n, command in enumerate(args.command):
                # The echoed line holds "$((N))", not the marker itself.
                send(f"{command}; echo guest-run-{n}=$?=$(({n}))")
                found = until(re.compile(rb"guest-run-%d=(\d+)=%d" % (n, n)))
                if not found:
                    break
                statuses[n] = int(found.group(1))
        send("poweroff -f" if args.fast_poweroff else "poweroff")
        powered_off = until(re.compile(
            rb"(?:kv260: stopped \(power off\)|"
            rb"(?:linux-test|c33-linuxd): stopped \(power off\) after \d+ clocks, (\d+) AXI errors)"))
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()

    print()
    for command, status in zip(args.command, statuses):
        print(f"guest-run: {'-' if status is None else status} {command}")
    ok = (powered_off and powered_off.group(1) in (None, b"0")
          and emu.returncode == 0 and all(s == 0 for s in statuses))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
