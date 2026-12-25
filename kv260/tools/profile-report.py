#!/usr/bin/env python3
"""Report KV260 Verilator stalls and retired instruction words between console lines."""
import argparse
import bisect
import collections
import csv
from pathlib import Path
import runpy


ROOT = Path(__file__).resolve().parents[2]
elf_symbols = runpy.run_path(ROOT / "linux/profile-report.py")["elf_symbols"]


def load_image(spec):
    try:
        bias, file = spec.split("=", 1)
        base, path = int(bias, 0), Path(file)
    except ValueError:
        raise argparse.ArgumentTypeError("expected LOAD_BIAS=ELF") from None
    sections, names, functions, starts, loads = elf_symbols(path)
    ranges = [(base + p[2], base + p[2] + p[4]) for p in loads if p[0] == 1 and p[6] & 1]
    if not ranges:
        raise ValueError(f"{path} lacks an executable PT_LOAD")

    def symbol(pc):
        offset = pc - base
        i = bisect.bisect_right(starts, offset) - 1
        if i >= 0:
            label, size = functions[starts[i]]
            if offset < starts[i] + size:
                return f"{path.name} {label}"
        for s, name in zip(sections, names):
            if s[2] & 4 and s[3] <= offset < s[3] + s[5]:
                return f"{path.name} {name}"
        return f"{path.name} ?"

    return ranges, symbol


def window(profile, start, end, exact=False):
    with profile.open() as f:
        rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))

    def matches(line, marker):
        return line == marker if exact else marker in line

    first = next((i for i, r in enumerate(rows) if not start or matches(r["console"], start)), None)
    if first is None:
        raise ValueError(f"missing start marker {start!r}")
    if end:
        last = next((i for i, r in enumerate(rows) if i > first and matches(r["console"], end)), None)
        if last is None:
            raise ValueError(f"missing end marker {end!r} after {start!r}")
        rows = rows[:last + 1]
    rows = rows[first:]
    if len(rows) < 2 or rows[0]["clocks"] == rows[-1]["clocks"]:
        raise ValueError("empty clock interval")
    return rows


def count_words(rows, path, ptbr=None):
    # A console newline and shutdown can share the last clock.
    expected = collections.Counter()
    for prev, row in zip(rows, rows[1:]):
        expected[int(row["clocks"])] += sum(int(row[k]) - int(prev[k]) for k in ("retired", "paired"))
    lo, hi = int(rows[0]["clocks"]), int(rows[-1]["clocks"])
    pcs = collections.Counter()
    contexts = collections.Counter()
    with path.open() as f:
        header = f.readline().split()
        columns = ["through_clock", "pc", "words"]
        tagged = header == columns + ["ptbr"]
        if not tagged and header != columns:
            raise ValueError(f"{path} lacks the LINUX_TEST_PC header")
        if ptbr is not None and not tagged:
            raise ValueError("--ptbr needs a log captured with LINUX_TEST_PC_CONTEXT=1")
        for line in f:
            fields = line.split()
            if len(fields) != len(header):
                raise ValueError(f"invalid PC row in {path}: {line.strip()}")
            clock = int(fields[0])
            if lo < clock <= hi:
                words = int(fields[2])
                # Always verify the sum across the whole machine. Selecting
                # one address space only changes the hotspot table.
                expected[clock] -= words
                context = int(fields[3], 16) if tagged else None
                if tagged:
                    contexts[context] += words
                if ptbr is None or context == ptbr:
                    pcs[context, int(fields[1], 16)] += words
    for clock, delta in expected.items():
        if delta:
            raise ValueError(f"PC counts differ by {delta} words at clock {clock}")
    if ptbr is not None and ptbr not in contexts:
        raise ValueError(f"PTBR {ptbr:#010x} didn't retire any words in this interval")
    return pcs, contexts


def report(args):
    rows = window(args.profile, args.start, args.end, args.exact)
    delta = {k: int(rows[-1][k]) - int(rows[0][k]) for k in rows[0] if k != "console"}
    cycles = delta["clocks"]
    total = delta["retired"] + delta["paired"]
    hot, contexts = symbols(args, rows) if args.pcs else (None, None)
    secondary = [n for k, n in delta.items() if k.startswith("cpu") and k.endswith("_words")]
    print(f'{rows[0]["clocks"]}..{rows[-1]["clocks"]}  {cycles:,} clocks  {total + sum(secondary):,} words')
    if secondary:
        print("  ".join(f"CPU{i} {n:,}" for i, n in enumerate([total, *secondary])))
        print("CPU0 detail and shared L2 counters")
    keys = list(delta)
    for k in keys[keys.index("run"):keys.index("sleep") + 1]:
        print(f"{100 * delta[k] / cycles:5.1f}% {delta[k]:12,} clocks  {k}")
    for k in keys[keys.index("walks"):]:
        count = delta[k] & 0xffffffff if k.startswith("l2_") else delta[k]
        print(f"       {count:12,}         {k}")
    if contexts:
        print("  share       words  address space")
        for context, n in contexts.most_common(args.limit):
            label = f"PTBR {context:#010x}" if context else "supervisor"
            print(f"{100 * n / total:6.2f}% {n:11,}  {label}")
    if hot:
        print("  share       words  virtual PC or symbol")
        for label, n in hot.most_common(args.limit):
            print(f"{100 * n / total:6.2f}% {n:11,}  {label}")


def symbols(args, rows):
    lookup = []
    for ranges, symbol in args.image:
        for lo, hi in ranges:
            if any(lo < end and hi > start for start, end, _ in lookup):
                raise ValueError(f"overlapping executable mappings at {lo:#x}..{hi:#x}")
            lookup.append((lo, hi, symbol))
    hot = collections.Counter()
    pcs, contexts = count_words(rows, args.pcs, args.ptbr)
    if lookup and args.ptbr is None and len(contexts) > 1:
        raise ValueError("select --ptbr before applying --image to multiple address spaces")
    for (context, pc), n in pcs.items():
        label = next((sym(pc) for lo, hi, sym in lookup if lo <= pc < hi), None)
        if label is None:
            label = "unmapped" if lookup else f"{pc:#010x}"
        if context is not None and args.ptbr is None and len(contexts) > 1:
            label = f"{context:#010x}  {label}"
        hot[label] += n
    return hot, contexts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path, help="LINUX_TEST_PROFILE output")
    parser.add_argument("--start", default="", help="start after the first matching line")
    parser.add_argument("--end", default="", help="include through the next matching line")
    parser.add_argument("--exact", action="store_true",
                        help="match whole lines so the shell echo of a command doesn't select a marker")
    parser.add_argument("--pcs", type=Path, help="LINUX_TEST_PC output from this run")
    parser.add_argument("--ptbr", type=lambda s: int(s, 0),
                        help="select the address space for PC counts (0 for supervisor)")
    parser.add_argument("--image", action="append", default=[], type=load_image,
                        metavar="LOAD_BIAS=ELF", help="repeat for each unstripped image")
    parser.add_argument("--limit", type=int, default=20)
    try:
        args = parser.parse_args()
        if (args.image or args.ptbr is not None) and not args.pcs:
            parser.error("--image and --ptbr require --pcs")
        report(args)
    except (OSError, ValueError, KeyError) as e:
        parser.error(str(e))


if __name__ == "__main__":
    main()
