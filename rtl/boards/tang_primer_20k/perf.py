"""Compare the FPGA cycle model with the original WikiReader ubench runs."""

import argparse
from pathlib import Path
import re
import shlex
import subprocess
import tempfile


CASES = {"alu": "alu", "wide": "wide", "load": "load", "store": "store",
         "long": "straight", "ext2": "ext2"}
EXTERNAL_CASES = {"loadseq": "loadseq", "storeseq": "storeseq", "loadseq8": "loadseq8",
                  "copyw": "copyb", "copyloop": "copyloop", "lddisp": "lddisp",
                  "f128": "f128", "f1024": "f1024"}
LOCATIONS = ("sdram", "ivram")
IMAGE_BYTES = 4096


def command_output(command):
    result = subprocess.run(command, stdout=subprocess.PIPE, text=True)
    if result.returncode:
        raise SystemExit(result.stdout or f"Command failed: {shlex.join(command)}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpu-mhz", type=float, default=60)
    parser.add_argument("--ddr-read-clocks", type=int, default=5)
    parser.add_argument("--nm", required=True)
    parser.add_argument("--vvp", required=True)
    parser.add_argument("simulation", type=Path)
    parser.add_argument("object", type=Path)
    parser.add_argument("text", type=Path)
    parser.add_argument("device_results", type=Path)
    args = parser.parse_args()
    if not 0 < args.cpu_mhz <= 500:
        parser.error("--cpu-mhz must be between 0 and 500")
    if args.ddr_read_clocks < 1:
        parser.error("--ddr-read-clocks must be positive")

    symbols = {}
    for line in command_output([args.nm, "--defined-only", str(args.object)]).splitlines():
        offset, _, name = line.split()
        symbols[name] = int(offset, 16)

    measurements = args.device_results.read_text()
    clock = re.search(r"^# microbenchmark, (\d+) MHz", measurements, re.MULTILINE)
    if clock is None:
        raise SystemExit("Original hardware measurements need a CPU clock")
    original_mhz = int(clock[1])
    device_cycles = {}
    for line in measurements.splitlines():
        fields = line.split()
        if fields[:1] == ["UB"]:
            device_cycles[" ".join(fields[1:-5])] = float(fields[-2])

    program = args.text.read_bytes()
    cpu_half_period = round(500_000 / args.cpu_mhz)
    modeled_mhz = 500_000 / cpu_half_period
    print(f"FPGA cycle model at {modeled_mhz:.2f} MHz, original hardware at {original_mhz} MHz")
    print(f"Modeled DDR3 read delay is {args.ddr_read_clocks} application clocks")
    print(f"{'Loop':<8} {'Code':<7} {'FPGA cycles/pass':>16} {'Original cycles/pass':>20} {'Original speed':>15}")
    with tempfile.TemporaryDirectory(prefix="wikireader-ubench-") as scratch:
        image = Path(scratch) / "code.hex"
        for name, symbol in (CASES | EXTERNAL_CASES).items():
            start, end = symbols[f"ub_{symbol}"], symbols[f"ub_{symbol}_end"]
            code = program[start:end]
            if len(code) != end - start or len(code) > IMAGE_BYTES:
                raise SystemExit(f"Invalid code range for {symbol}")
            contents = code.ljust(IMAGE_BYTES, b"\x00")
            image.write_text("".join(contents[i:i + 16][::-1].hex() + "\n"
                                     for i in range(0, len(contents), 16)))
            for location in LOCATIONS if name in CASES else ("sdram",):
                command = [*shlex.split(args.vvp), str(args.simulation), f"+image={image}",
                           f"+length={len(code)}", f"+half_period={cpu_half_period}",
                           f"+ddr_read_clocks={args.ddr_read_clocks}"]
                if location == "ivram":
                    command.append("+ivram")
                result = command_output(command)
                match = re.search(r"(\d+) cycles in (\d+) passes", result)
                if match is None:
                    raise SystemExit(result)
                cycles, passes = map(int, match.groups())
                fpga_cycles = cycles / passes
                hardware_cycles = device_cycles.get(f"{name} {location}", device_cycles.get(name))
                if hardware_cycles is None:
                    raise SystemExit(f"Missing original hardware measurement for {name} in {location}")
                ratio = hardware_cycles / fpga_cycles * modeled_mhz / original_mhz
                print(f"{name:<8} {location:<7} {fpga_cycles:>16.2f} {hardware_cycles:>20.2f} {ratio:>14.1%}")


if __name__ == "__main__":
    main()
