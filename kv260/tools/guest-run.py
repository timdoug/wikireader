#!/usr/bin/env python3
"""Install files in a copy of the ELF image and run commands on it in
wremu-kv260, linux-test or c33-linuxd. This supports test programs that qemu-c33
can't run, such as those that need robust futex lists or POSIX message
queue notification.

    guest-run.py [--disk IMAGE] [--grow MIB] [--install HOST:GUEST]...
                 [--kernel VMLINUX] [--dtb DTB] [--emulator PROGRAM] [--ram MIB]
                 [--timeout SECONDS] COMMAND...

--grow adds MIB mebibytes to the copy and its file system first. Each
--install writes a file, or a directory with every file under it,
to the guest path GUEST of the copy with debugfs, as mode 0755, making
the parent directories. The copy is booted with -x, each COMMAND runs in
the shell in turn, and its exit status is printed as
"guest-run: STATUS COMMAND". The guest powers off through the syscon
register at the end. The exit status is 0 when every command exits with
status 0 and the machine powers off cleanly. For linux-test and c33-linuxd,
the reported AXI error count must also be zero.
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

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
PROMPT = b"/ # "
E2FSPROGS = ["", "/opt/homebrew/opt/e2fsprogs/sbin/"]


def e2fsprogs(tool):
    for prefix in E2FSPROGS:
        if shutil.which(prefix + tool):
            return prefix + tool
    sys.exit(f"guest-run: {tool} (e2fsprogs) is needed")


def install(disk, pairs):
    # Replay a journal left by a guest that was not shut down cleanly, or
    # the guest's own replay at mount overwrites the blocks written here.
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"guest-run: e2fsck failed with status {fsck.returncode}")
    files = []
    for pair in pairs:
        host, _, guest = pair.partition(":")
        host, guest = Path(host), PurePosixPath(guest)
        if host.is_dir():
            files += [(p, guest / p.relative_to(host).as_posix())
                      for p in sorted(host.rglob("*")) if p.is_file()]
        else:
            files.append((host, guest))
    dirs = sorted({d for _, g in files for d in g.parents if str(d) != "/"},
                  key=lambda d: len(d.parts))
    # debugfs mkdir on an existing directory can leave an unlinked inode
    # and inconsistent allocation bitmaps (e2fsprogs 1.47.4). A failed
    # stat reports the missing path on stderr but still exits with zero.
    commands = ""
    for directory in dirs:
        stat = subprocess.run([e2fsprogs("debugfs"), "-R", f"stat {directory}", str(disk)],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True)
        if not stat.stdout:
            commands += f"mkdir {directory}\n"
    for host, guest in files:
        commands += (f"rm {guest}\nwrite {host} {guest}\n"
                     f"set_inode_field {guest} mode 0100755\n")
    subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                   input=commands.encode(), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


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
    ap.add_argument("--ram", type=int, metavar="MIB", help="guest RAM size for linux-test")
    ap.add_argument("--timeout", type=int, default=1800,
                    help="seconds for the whole run")
    ap.add_argument("command", nargs="+")
    args = ap.parse_args()

    statuses = [None] * len(args.command)
    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        if args.grow:
            with open(disk, "r+b") as f:
                f.truncate(disk.stat().st_size + (args.grow << 20))
            subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            subprocess.run([e2fsprogs("resize2fs"), str(disk)], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        install(disk, args.install)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-m", str(args.ram)] if args.ram else []) +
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
                if left <= 0 or emu.poll() is not None:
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
        send("poweroff")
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
