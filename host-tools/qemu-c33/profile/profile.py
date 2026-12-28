#!/usr/bin/env python3
"""Total a file from the profile plugin by function and instruction.

    profile.py [--nm NM] [--top N] COUNTS PROGRAM

PROGRAM is the unstripped C33 executable, linked with -static: the counts
name run-time addresses, which match the symbols of a fixed-address
program only. A unit of qemu-c33 is one instruction with the prefixes and
the delay slot, so the total is in units.
"""
import argparse
import bisect
import collections
import subprocess

FPU = ("fadd.d", "fsub.d", "fmul.d", "fdiv.d", "fcmp.d", "fcmp.s", None,
       None, "itof.d", "utof.d", "ftoi.d", "ftou.d", "fcvt.d.s", "fcvt.s.d",
       None, None)


def symbols(nm, program):
    table = []
    out = subprocess.run([nm, "-nC", program], capture_output=True,
                         text=True, check=True).stdout
    for line in out.splitlines():
        fields = line.split(None, 2)
        if len(fields) == 3 and fields[1] in "tTwW":
            table.append((int(fields[0], 16), fields[2]))
    return [a for a, _ in table], [n for _, n in table]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nm", default="c33mmu-linux-gnu-nm")
    ap.add_argument("--top", type=int, default=30)
    ap.add_argument("counts")
    ap.add_argument("program")
    args = ap.parse_args()
    addresses, names = symbols(args.nm, args.program)
    functions, fpu = collections.Counter(), collections.Counter()
    total = 0
    with open(args.counts) as counts:
        for line in counts:
            pc, units, runs, code = line.split()
            runs = int(runs)
            work = int(units) * runs
            total += work
            i = bisect.bisect_right(addresses, int(pc, 16)) - 1
            functions[names[i] if i >= 0 else "?"] += work
            code = bytes.fromhex(code)
            for k in range(0, len(code), 2):
                word = code[k] | code[k + 1] << 8
                if word >> 12 == 0xe and FPU[word >> 8 & 15]:
                    fpu[FPU[word >> 8 & 15]] += runs
    print(f"{total} units")
    for name, n in fpu.most_common():
        print(f"{100 * n / total:6.2f}%  {n:14d}  {name}")
    print()
    for name, n in functions.most_common(args.top):
        print(f"{100 * n / total:6.2f}%  {n:14d}  {name}")


if __name__ == "__main__":
    main()
