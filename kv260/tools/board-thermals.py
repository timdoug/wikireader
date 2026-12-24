#!/usr/bin/env python3
"""Read KV260 temperatures and power on Ubuntu. The RPM field stays empty
when the driver only reports the requested fan PWM.

    ssh ubuntu@kv260 python3 - --count 12 < kv260/tools/board-thermals.py
"""
import argparse
import csv
import math
import sys
import time
from pathlib import Path


def monitor(root, name):
    # The hwmon numbers can change between boots.
    for sensor in root.glob("hwmon*/name"):
        if sensor.read_text().strip() == name:
            return sensor.parent
    raise SystemExit(f"Couldn't find {name} under {root}")


def sample(ams, fan, power):
    # The Kria image exposes the PS local, PS remote and PL sensors in
    # that order. The PWM driver can work without a tachometer input.
    temps = [int((ams / f"temp{i}_input").read_text()) for i in (1, 2, 3)]
    pwm = int((fan / "pwm1").read_text())
    tach = fan / "fan1_input"
    rpm = int(tach.read_text()) if tach.exists() else ""
    watts = int((power / "power1_input").read_text()) / 1e6
    return [*(f"{t / 1000:.2f}" for t in temps), pwm, rpm, f"{watts:.3f}"]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--count", type=int, default=1, help="number of samples")
    ap.add_argument("--interval", type=float, default=5, help="seconds between samples")
    args = ap.parse_args()
    if args.count < 1 or not math.isfinite(args.interval) or args.interval <= 0:
        ap.error("--count and --interval must be positive and finite")

    root = Path("/sys/class/hwmon")
    sensors = [monitor(root, name) for name in ("ams", "pwmfan", "ina260_u14")]
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow(["elapsed_s", "lpd_C", "fpd_C", "pl_C", "pwm_255", "rpm", "som_W"])
    start = time.monotonic()
    for i in range(args.count):
        if i:
            time.sleep(max(0, start + i * args.interval - time.monotonic()))
        out.writerow([f"{time.monotonic() - start:.2f}", *sample(*sensors)])
        sys.stdout.flush()


if __name__ == "__main__":
    main()
