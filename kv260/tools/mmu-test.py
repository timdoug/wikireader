#!/usr/bin/env python3
"""Boot the MMU kernel on wremu-kv260's extended core and run mmutest.

    mmu-test.py --disk IMAGE --mmutest BINARY [--kernel VMLINUX] [--dtb DTB]

The disk is copied, mmutest is written into the copy as /usr/bin/mmutest
with debugfs, and the copy is booted with -x. The test passes when the
shell comes up, every mmutest check passes, and the guest powers off
through the syscon register.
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


def e2fsprogs(tool):
    for prefix in E2FSPROGS:
        if shutil.which(prefix + tool):
            return prefix + tool
    sys.exit(f"mmu-test: {tool} (e2fsprogs) is needed to install mmutest")


def install(disk, binary):
    # A guest that was not shut down cleanly leaves its journal to replay;
    # replay it first, or the guest's own replay at mount overwrites the
    # blocks written here.
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"mmu-test: e2fsck failed with status {fsck.returncode}")
    commands = (f"rm /usr/bin/mmutest\n"
                f"write {binary} /usr/bin/mmutest\n"
                f"set_inode_field /usr/bin/mmutest mode 0100755\n")
    subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                   input=commands.encode(), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--disk", required=True,
                    help="an ext4 system image; a copy is booted")
    ap.add_argument("--mmutest", default=ARTIFACTS / "mmutest")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        install(disk, args.mmutest)
        emu = subprocess.Popen(
            [str(args.emulator), "-x", "-k", str(args.kernel),
             "-d", str(args.dtb), "-b", str(disk)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        out = b""
        deadline = time.monotonic() + TIMEOUT

        def until(marker):
            nonlocal out
            found = (lambda: marker.search(out)) if hasattr(marker, "search") \
                else (lambda: marker in out)
            while not found():
                left = deadline - time.monotonic()
                if left <= 0 or emu.poll() is not None:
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

        ok = until(PROMPT)
        if ok:
            send("mmutest; echo mmutest-status=$?")
            # The echoed command holds "mmutest-status=" without a digit.
            ok = until(re.compile(rb"mmutest-status=\d"))
            ok = ok and b"mmutest-status=0" in out
            ok = ok and b" 0 failed" in out
        send("poweroff")
        powered_off = until(b"kv260: stopped (power off)")
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        powered_off = powered_off and emu.returncode == 0
        print(f"\nemulator exit status {emu.returncode}")

    if ok and powered_off:
        print("\nKV260 MMU test passed: the MMU kernel ran the FDPIC "
              "userland and every mmutest check, and powered off.")
        return 0
    print("\nKV260 MMU test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
