#!/usr/bin/env python3
"""Boot the MMU kernel on the extended core and run mmutest: in wremu-kv260,
in the fabric testbench, or on the board through c33-linuxd.

    mmu-test.py --disk IMAGE --mmutest BINARY [--kernel VMLINUX] [--dtb DTB]
                [--emulator PROGRAM] [--core-time] [--ram MIB] [--cpus N] [--expect-cpus N]
                [--musl-tests DIR] [--no-compilers] [--fast-poweroff] [--timeout SECONDS]

The disk is copied, mmutest and linux/cc-tests/ are written into the copy
with debugfs, and the copy is booted with -x. The test passes when the
shell comes up, every mmutest check passes, TinyCC and PCC build and run
each of linux/cc-tests/ (the command lines in runs.json), and the guest
powers off through the syscon register.
With --cpus, wremu-kv260 emulates that many CPUs and the test checks
that Linux brought them online. Use --expect-cpus to check a machine
with a fixed CPU count, or to test a kernel booted with maxcpus.

--musl-tests names the output of linux/musl/tests.sh. Its programs are
written to /mnt/sd under the names of linux/card/tests.list, with
linux/card/bin/t, and run as app-test.py and t run them on the WikiReader.
--no-compilers leaves out the TinyCC and PCC tests, for an image built
without them, such as the ELF image of linux/buildroot/kv260-mmu.fragment.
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

from guest_image import install_files

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"
CC_TESTS = ROOT / "linux/cc-tests"
CARD = ROOT / "linux/card"
# app-test.py's command line and markers, then those of linux/card/bin/t,
# which writes its output to /mnt/sd/thread.txt. The quotes keep the echoed
# command line from matching the last marker.
MUSL_COMMANDS = " && ".join(
    f"/mnt/sd/{name}.bin" for name in
    "reloc origr orign execstk devmem glob time64 malloc bp sysabi sigtest".split()
) + " && ipcs -a && echo C33 LINUX APP PA''SS"
MUSL_MARKERS = ["RELOCATION PASS", "ORIGIN PASS", "EXEC STACK PASS",
                "DEVMEM PASS", "GLOB PASS", "TIME64 PASS", "MALLOC PASS",
                "BREAKPOINT PASS", "C33 syscall ABI test passed",
                "SIGNAL PASS:", "C33 LINUX APP PASS"]
THREAD_MARKERS = ["NPTL PASS", "PTHREAD PASS", "STATIC PTHREAD PASS",
                  "ATOMIC PASS", "IPC PASS", "CXX PASS", "BENCH PASS",
                  "STRACE PASS"]
GUEST_CC_TESTS = "/usr/share/cc-tests"
PROMPT = b"/ # "
TIMEOUT = 1800


def install(disk, binary, musl_tests, compilers=True):
    files = {"/usr/bin/mmutest": (binary, 0o755)}
    if compilers:
        for source in sorted(CC_TESTS.glob("*.c")):
            files[f"{GUEST_CC_TESTS}/{source.name}"] = (source, 0o644)
    if musl_tests:
        for name, built in musl_programs():
            files[f"/mnt/sd/{name}"] = (Path(musl_tests, built), 0o755)
        files["/mnt/sd/bin/t"] = (CARD / "bin/t", 0o755)
    install_files(disk, files)


def musl_programs():
    for line in (CARD / "tests.list").read_text().splitlines():
        if line and not line.startswith("#"):
            yield line.split()


def musl_tests(until, send, output):
    send(MUSL_COMMANDS + "; echo musl-status=$?")
    if not until(re.compile(rb"musl-status=\d")):
        return False
    send("/mnt/sd/bin/t; echo t-status=$?; cat /mnt/sd/thread.txt; "
         "echo thread-done=$((1))")
    if not until(re.compile(rb"thread-done=1")):
        return False
    log = output().decode(errors="replace")
    missing = [m for m in MUSL_MARKERS + THREAD_MARKERS if m not in log]
    for marker in missing:
        print(f"mmu-test: missing {marker!r}")
    # mmutest-status=0 also ends in t-status=0. Match whole output lines.
    lines = log.splitlines()
    return not missing and "musl-status=0" in lines and "t-status=0" in lines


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
                    help="guest RAM in MiB for wremu-kv260 or linux-test")
    ap.add_argument("--cpus", choices=("1", "2", "4"),
                    help="emulate and check this many online CPUs in wremu-kv260")
    ap.add_argument("--expect-cpus", choices=("1", "2", "4"),
                    help="require this many online CPUs without changing hardware")
    ap.add_argument("--musl-tests", type=Path,
                    help="the output directory of linux/musl/tests.sh")
    ap.add_argument("--no-compilers", action="store_true",
                    help="leave out the TinyCC and PCC tests")
    ap.add_argument("--fast-poweroff", action="store_true",
                    help="skip init shutdown in the temporary guest after the tests")
    ap.add_argument("--timeout", type=int, default=TIMEOUT,
                    help="seconds for the whole run")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        install(disk, args.mmutest, args.musl_tests, not args.no_compilers)
        emu = subprocess.Popen(
            [str(args.emulator), "-x"] + (["-c"] if args.core_time else []) +
            (["-p", args.cpus] if args.cpus else []) +
            (["-m", str(args.ram)] if args.ram is not None else []) +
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

        ok = until(PROMPT)
        count = args.expect_cpus or args.cpus
        if ok and count:
            send("echo online=$(cat /sys/devices/system/cpu/online)")
            expected = {"1": b"0", "2": b"0-1", "4": b"0-3"}[count]
            ok = (until(re.compile(rb"^online=.*\n", re.M)) and
                  b"online=" + expected in out.splitlines())
            if not ok:
                print(f"mmu-test: expected {count} online CPUs", file=sys.stderr)
        if ok:
            send("mmutest; echo mmutest-status=$?")
            # The echoed command holds "mmutest-status=" without a digit.
            ok = until(re.compile(rb"mmutest-status=\d"))
            ok = ok and b"mmutest-status=0" in out
            ok = ok and b" 0 failed" in out
        if ok and args.musl_tests:
            ok = musl_tests(until, send, lambda: out)
        if ok and not args.no_compilers:
            ok = compile_tests(until, send, lambda: out)
        send("poweroff -f" if args.fast_poweroff else "poweroff")
        powered_off = until(re.compile(
            rb"kv260: stopped \(power off\)|"
            rb"(?:linux-test|c33-linuxd): stopped \(power off\) after \d+ clocks, 0 AXI errors"))
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        powered_off = powered_off and emu.returncode == 0
        print(f"\nemulator exit status {emu.returncode}")

    if ok and powered_off:
        parts = ["every mmutest check"]
        if args.musl_tests:
            parts.append("the musl regression programs")
        if not args.no_compilers:
            parts.append("the compiler tests")
        print("\nKV260 MMU test passed: the MMU kernel booted the image, ran "
              + ", ".join(parts) + ", and powered off.")
        return 0
    print("\nKV260 MMU test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
