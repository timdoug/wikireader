#!/usr/bin/env python3
"""Check CPU identity and clocks in an MMU guest on a temporary disk.

Pass the expected core frequency in Hz, then any guest-run.py options.
Use 0 to test a legacy device tree without a CPU clock.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hz", type=int, help="expected core frequency in Hz")
    args, options = parser.parse_known_args()
    runner = Path(__file__).with_name("guest-run.py")
    with tempfile.TemporaryDirectory() as work:
        console = Path(work, "inittab")
        console.write_text("::sysinit:/etc/init.d/rcS\nttyEP0::respawn:-/bin/sh\n")
        result = subprocess.run(
            [sys.executable, str(runner), *options, "--fast-poweroff",
             "--install", f"{console}:/etc/inittab", "cat /proc/cpuinfo",
             "cat /sys/devices/system/clocksource/clocksource0/current_clocksource"],
            stdout=subprocess.PIPE, text=True, errors="replace")
    print(result.stdout, end="")
    if result.returncode:
        return result.returncode

    lines = result.stdout.splitlines()
    info = {k.strip(): v.strip() for k, v in
            (line.split(":", 1) for line in lines if ":" in line)}
    clock = (f"{args.hz // 1000000}.{args.hz // 10000 % 100:02} MHz"
             if args.hz else "unknown")
    expected = {"clock": clock, "timer clock": "60.00 MHz",
                "cpu model": "C33 extended", "MMU": "Sv32"}
    for key, value in expected.items():
        if info.get(key) != value:
            sys.exit(f"Expected {key} = {value}, got {info.get(key)!r}")
    if "s1c33-t16" not in lines:
        sys.exit("Expected the s1c33-t16 clocksource")
    print(f"CPU info passed at {clock} with a {info['timer clock']} timer")
    return 0


if __name__ == "__main__":
    sys.exit(main())
