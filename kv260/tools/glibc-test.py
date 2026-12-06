#!/usr/bin/env python3
"""Run the glibc port's test programs on the ELF image in wremu-kv260.

    glibc-test.py [--disk IMAGE] [--glibc DIR] [--kernel VMLINUX] [--dtb DTB]
                  [--emulator PROGRAM] [--core-time] [--timeout SECONDS]

--glibc names the output of linux/glibc/tests.sh: bin/ holds the test
programs of linux/glibc/tests/, dynamic and -static, and lib/ the shared
runtime, ld-linux-c33mmu.so.1 and the multiarch directory c33mmu-linux-gnu/.
The disk, the ELF image of linux/buildroot/kv260-mmu.fragment by default,
is copied; lib/ is written to /lib and the programs to /usr/bin of the
copy with debugfs, and the copy is booted with -x. The
test passes when each program prints "GLIBC PASS" and exits with status
0, and the guest powers off through the syscon register.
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
    sys.exit(f"glibc-test: {tool} (e2fsprogs) is needed to install glibc")


def install(disk, glibc):
    # Replay a journal left by a guest that was not shut down cleanly, or
    # the guest's own replay at mount overwrites the blocks written here.
    fsck = subprocess.run([e2fsprogs("e2fsck"), "-fy", str(disk)],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if fsck.returncode not in (0, 1, 2):
        sys.exit(f"glibc-test: e2fsck failed with status {fsck.returncode}")
    commands = ""
    lib = Path(glibc, "lib")
    for path in sorted(lib.rglob("*")):
        guest = f"/lib/{path.relative_to(lib)}"
        if path.is_dir():
            commands += f"mkdir {guest}\n"
        else:
            commands += (f"rm {guest}\nwrite {path} {guest}\n"
                         f"set_inode_field {guest} mode 0100755\n")
    programs = sorted(p.name for p in Path(glibc, "bin").iterdir())
    for name in programs:
        guest = f"/usr/bin/{name}"
        commands += (f"rm {guest}\nwrite {Path(glibc, 'bin', name)} {guest}\n"
                     f"set_inode_field {guest} mode 0100755\n")
    result = subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                            input=commands.encode(), capture_output=True,
                            check=True)
    if b"Could not allocate" in result.stderr or b"No free space" in result.stderr:
        sys.exit("glibc-test: the image is full")
    return programs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--disk", default=ARTIFACTS / "linux.img",
                    help="an ext4 system image; a copy is booted")
    ap.add_argument("--glibc", default=ROOT / "linux/artifacts/kv260-glibc",
                    help="the output directory of linux/glibc/tests.sh")
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260",
                    help="wremu-kv260, or kv260/build/wremu-kv260-rtl for "
                    "the RTL core")
    ap.add_argument("--core-time", action="store_true",
                    help="pass -c: the timers count core clocks")
    ap.add_argument("--timeout", type=int, default=TIMEOUT,
                    help="seconds for the whole run")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        programs = install(disk, args.glibc)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-c"] if args.core_time else []) +
            ["-k", str(args.kernel), "-d", str(args.dtb), "-b", str(disk)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        out = b""
        deadline = time.monotonic() + args.timeout

        def until(marker):
            nonlocal out
            while not marker.search(out):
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

        ok = until(re.compile(re.escape(PROMPT)))
        results = {}
        for name in programs:
            if not ok:
                break
            # The echoed command holds "status=$?", not a digit.
            start = len(out)
            send(f"{name}; echo {name}-status=$?")
            ok = until(re.compile(rf"{re.escape(name)}-status=\d+".encode()))
            log = out[start:]
            results[name] = (ok and f"{name}-status=0".encode() in log
                             and b"GLIBC PASS" in log)
        send("poweroff")
        powered_off = until(re.compile(rb"kv260: stopped \(power off\)"))
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        powered_off = powered_off and emu.returncode == 0
        print(f"\nemulator exit status {emu.returncode}")

    for name in programs:
        print(f"glibc-test: {name}: "
              f"{'PASS' if results.get(name) else 'FAIL'}")
    if ok and powered_off and all(results.get(n) for n in programs):
        print("\nKV260 glibc test passed: every program passed and the guest "
              "powered off.")
        return 0
    print("\nKV260 glibc test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
