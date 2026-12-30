#!/usr/bin/env python3
"""Run the Rust programs built for Linux on the extended core
(WR_RUST_BACKEND=llvm-mmu) on the MMU system in wremu-kv260, and check what
they print: stdhello, unwindtest and abitest from ./build-linux.sh, and
mmutest from mmutest/build.sh, static and dynamic. The dynamic one takes
libunwind.so.1 from the LLVM sysroot, which goes in the copy of the image.

    test-mmu.py [--cpus N] [--disk IMAGE] [--qemu]

--qemu runs them with qemu-c33 in the wr-linux VM instead."""

import argparse
from pathlib import Path
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
SYSROOT = ROOT / "host-tools/toolchain-c33/work/llvm-sysroot-mmu"
QEMU = "$HOME/wr-linux/qemu-c33-work/qemu-11.2.0/build-static/qemu-c33"
FILES = {
    "stdhello": HERE / "stdhello/stdhello-mmu.bin",
    "unwindtest": HERE / "unwindtest/unwindtest-mmu.bin",
    "abitest": HERE / "abitest/abitest-mmu.bin",
    "mmutest": HERE / "mmutest/mmutest-mmu.bin",
    "mmutest-shared": HERE / "mmutest/mmutest-shared-mmu.bin",
    "libplugin.so": HERE / "mmutest/libplugin-mmu.bin",
}
SUMS = ", ".join(f"{i}: {500500 * (i + 1)}" for i in range(4))
EXPECTED = [
    "stdhello: 3 args",
    "stdhello: file round trip: written by Rust on the C33",
    f"stdhello: thread sums {{{SUMS}}}",
    "stdhello: done in ",
    'unwindtest: caught "bottom reached", drops 0x1f',
    'unwindtest: thread panicked with &str "thread 7"',
    "unwindtest: second panic caught true, drops 0x11f",
    "unwindtest: done",
    "0 failures: ABI PASS",
    "mmutest: shared library ok",
]


def commands(folder):
    return [f"{folder}/stdhello one two", f"{folder}/unwindtest", f"{folder}/abitest",
            f"{folder}/mmutest", f"{folder}/mmutest-shared {folder}/libplugin.so"]


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cpus", choices=("1", "2", "4"), default="4")
    parser.add_argument("--disk", type=Path)
    parser.add_argument("--qemu", action="store_true")
    args = parser.parse_args()
    for path in FILES.values():
        if not path.exists():
            raise SystemExit(f"missing: {path} (build-linux.sh, mmutest/build.sh)")

    if args.qemu:
        # The VM mounts this checkout. Child processes start through
        # binfmt_misc, with the same QEMU_LD_PREFIX.
        script = "\n".join([
            f"export QEMU_LD_PREFIX='{SYSROOT}'", "d=$(mktemp -d)",
            *(f"cp '{path}' $d/{name}" for name, path in FILES.items()),
            *(f"{QEMU} {c}; s=$?; echo status=$s" for c in commands("$d")),
            "rm -r $d"])
        command = ["limactl", "shell", "--workdir", "/", "wr-linux", "--", "sh", "-c", script]
        ok = re.compile(r"^status=0$", re.M)
    else:
        command = [sys.executable, str(ROOT / "kv260/tools/guest-run.py"),
                   "--cpus", args.cpus, "--fast-poweroff"]
        if args.disk:
            command += ["--disk", str(args.disk)]
        for name, path in FILES.items():
            command += ["--install", f"{path}:/root/{name}"]
        command += ["--install", f"{SYSROOT}/usr/lib/libunwind.so.1:/usr/lib/libunwind.so.1"]
        command += commands("/root")
        ok = re.compile(r"^guest-run: 0 ", re.M)
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = result.stdout.decode(errors="replace").replace("\r", "")
    missing = [line for line in EXPECTED if line not in log]
    if (missing or result.returncode or len(ok.findall(log)) != len(commands(""))
            or log.count("mmutest: PASS") != 2):
        print(log, file=sys.stderr)
        raise SystemExit("Rust on the MMU system failed; missing: " + ", ".join(missing or ["-"]))
    print("Rust passed on the MMU system: std, unwinding, the C ABI, threads, processes, "
          "stack overflow, backtraces, TCP and a shared library")


if __name__ == "__main__":
    main()
