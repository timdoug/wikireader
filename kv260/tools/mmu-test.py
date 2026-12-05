#!/usr/bin/env python3
"""Boot the MMU kernel on the extended core and run mmutest: in wremu-kv260,
in the fabric testbench, or on the board through c33-linuxd.

    mmu-test.py --disk IMAGE --mmutest BINARY [--kernel VMLINUX] [--dtb DTB]
                [--emulator PROGRAM] [--core-time] [--ram MIB]
                [--timeout SECONDS]

The disk is copied, mmutest and linux/cc-tests/ are written into the copy
with debugfs, and the copy is booted with -x. The test passes when the
shell comes up, every mmutest check passes, TinyCC and PCC build and run
each of linux/cc-tests/ (the command lines in runs.json), and the guest
powers off through the syscon register.
"""
import argparse
import json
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
CC_TESTS = ROOT / "linux/cc-tests"
GUEST_CC_TESTS = "/usr/share/cc-tests"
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
                f"set_inode_field /usr/bin/mmutest mode 0100755\n"
                f"mkdir {GUEST_CC_TESTS}\n")
    for source in sorted(CC_TESTS.glob("*.c")):
        guest = f"{GUEST_CC_TESTS}/{source.name}"
        commands += f"rm {guest}\nwrite {source} {guest}\n"
    subprocess.run([e2fsprogs("debugfs"), "-w", "-f", "-", str(disk)],
                   input=commands.encode(), check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def compile_tests(until, send, output):
    runs = json.loads((CC_TESTS / "runs.json").read_text())
    commands = [f"cd /tmp && cp {GUEST_CC_TESTS}/*.c ."]
    for cc, tests in runs.items():
        for lines in tests.values():
            commands += [f"({line}) | sed 's/^/{cc} /'" for line in lines]
    # The echoed command holds "cc-tests-done=$((1))", not the result.
    commands.append("echo cc-tests-done=$((1))")
    send("; ".join(commands))
    if not until(re.compile(rb"cc-tests-done=1")):
        return False
    log = output().decode(errors="replace")
    ok = True
    for cc, tests in runs.items():
        for name, lines in tests.items():
            passes = len(re.findall(rf"^{cc} {name}: PASS", log, re.M))
            print(f"mmu-test: {cc} {name}: {passes} of {len(lines)} runs "
                  "passed")
            ok = ok and passes == len(lines)
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--disk", required=True,
                    help="an ext4 system image; a copy is booted")
    ap.add_argument("--mmutest", default=ARTIFACTS / "mmutest")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260",
                    help="wremu-kv260, kv260/build/wremu-kv260-rtl for the "
                    "RTL core, kv260/build/linux-test for the fabric, or "
                    "c33-linuxd on the board")
    ap.add_argument("--core-time", action="store_true",
                    help="pass -c: the timers count core clocks")
    ap.add_argument("--ram", type=int,
                    help="pass -m: guest RAM in MiB (linux-test only)")
    ap.add_argument("--timeout", type=int, default=TIMEOUT,
                    help="seconds for the whole run")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        install(disk, args.mmutest)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-c"] if args.core_time else []) +
            (["-m", str(args.ram)] if args.ram else []) +
            ["-k", str(args.kernel),
             "-d", str(args.dtb), "-b", str(disk)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        out = b""
        deadline = time.monotonic() + args.timeout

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
        if ok:
            ok = compile_tests(until, send, lambda: out)
        send("poweroff")
        # wremu-kv260 and wremu-kv260-rtl print "kv260: stopped (power
        # off)", linux-test prints "linux-test: stopped (power off)" and
        # c33-linuxd prints "c33-linuxd: stopped (power off)".
        powered_off = until(re.compile(rb"(kv260|linux-test|c33-linuxd): stopped \(power off\)"))
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        powered_off = powered_off and emu.returncode == 0
        print(f"\nemulator exit status {emu.returncode}")

    if ok and powered_off:
        print("\nKV260 MMU test passed: the MMU kernel ran the FDPIC "
              "userland, every mmutest check and the compiler tests, and "
              "powered off.")
        return 0
    print("\nKV260 MMU test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
