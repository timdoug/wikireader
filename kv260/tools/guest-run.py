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


def debugfs_path(path):
    value = str(path)
    if any(c in value for c in '"\n\r'):
        sys.exit(f"guest-run: unsupported debugfs path {value!r}")
    return f'"{value}"'


def inode_types(disk, paths):
    # One read-only pass for the entire tree. debugfs exits successfully
    # even when a pathname lookup fails, and echoes each command on stdout.
    batch = "".join(f"stat {debugfs_path(path)}\n" for path in paths)
    stat = subprocess.run([e2fsprogs("debugfs"), "-f", "-", str(disk)],
                          input=batch, capture_output=True, text=True,
                          env=dict(os.environ, LC_ALL="C"), check=True)
    blocks = re.split(r"^debugfs: stat .*\n", stat.stdout, flags=re.M)[1:]
    if len(blocks) != len(paths):
        sys.exit(f"guest-run: couldn't inspect {disk}: {stat.stderr.strip()}")
    kinds = {}
    for path, block in zip(paths, blocks):
        match = re.search(r"^Inode: .*?Type: (\S+)", block)
        if match:
            kinds[path] = match.group(1)
        elif block.strip():
            sys.exit(f"guest-run: couldn't read inode type for {path}")
    return kinds


def install(disk, pairs):
    # Replay a journal left by a guest that was not shut down cleanly, or
    # the guest's own replay at mount overwrites the blocks written here.
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"guest-run: e2fsck failed with status {fsck.returncode}")
    files = {}
    for pair in pairs:
        host, _, guest = pair.partition(":")
        if not host or not guest:
            sys.exit(f"guest-run: expected HOST:GUEST, got {pair!r}")
        host, guest = Path(host), PurePosixPath("/") / guest
        if host.is_dir():
            files.update((guest / p.relative_to(host).as_posix(), p)
                         for p in sorted(host.rglob("*")) if p.is_file())
        elif host.is_file():
            files[guest] = host
        else:
            sys.exit(f"guest-run: missing input {host}")
    if not files:
        return
    dirs = sorted({d for g in files for d in g.parents if str(d) != "/"},
                  key=lambda d: len(d.parts))
    # debugfs mkdir on an existing directory can leave an unlinked inode
    # and inconsistent allocation bitmaps (e2fsprogs 1.47.4).
    kinds = inode_types(disk, [*dirs, *files])
    commands = []
    for directory in dirs:
        if directory in files or kinds.get(directory) not in (None, "directory", "symlink"):
            sys.exit(f"guest-run: {directory} must be a directory")
        if directory not in kinds:
            commands.append(f"mkdir {debugfs_path(directory)}")
    for guest, host in files.items():
        if kinds.get(guest) == "directory":
            sys.exit(f"guest-run: {guest} is a directory, supply the guest filename")
        target = debugfs_path(guest)
        if guest in kinds:
            commands.append(f"rm {target}")
        commands.extend((f"write {debugfs_path(host)} {target}",
                         f"set_inode_field {target} mode 0100755"))
    result = subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                            input="\n".join(commands) + "\n", check=True, text=True,
                            capture_output=True, env=dict(os.environ, LC_ALL="C"))
    # A write can allocate its inode and then fail, e.g. on a full disk.
    # Only the debugfs version banner belongs on stderr here.
    errors = [line for line in result.stderr.splitlines() if not line.startswith("debugfs ")]
    if errors or len(re.findall(r"^Allocated inode:", result.stdout, re.M)) != len(files):
        sys.exit(f"guest-run: couldn't install all files: {result.stderr.strip()}")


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
