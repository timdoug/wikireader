#!/usr/bin/env python3
"""Print the counter differences between two console lines of linux-test profiles.

Each TSV is a LINUX_TEST_PROFILE file. The first row whose console text is
FROM and the next one whose text is TO bound the interval. Counters that
stay at zero in every file are left out.
"""
import argparse
import csv
from pathlib import Path
import sys


def interval(path, start, end):
    with path.open(newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    labels = [row["console"].strip() for row in rows]
    i = labels.index(start)
    j = labels.index(end, i + 1)
    return {k: int(rows[j][k]) - int(rows[i][k]) for k in rows[0]
            if k != "console" and rows[i][k].isdigit() and rows[j][k].isdigit()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("start", metavar="FROM")
    parser.add_argument("end", metavar="TO")
    parser.add_argument("profile", nargs="+", type=Path)
    args = parser.parse_args()
    try:
        runs = [interval(p, args.start, args.end) for p in args.profile]
    except (OSError, KeyError, ValueError) as e:
        parser.error(str(e))
    names = list(dict.fromkeys(k for run in runs for k in run))
    print(" " * 20 + "".join(f"{p.stem[-13:]:>14}" for p in args.profile))
    for name in names:
        if any(run.get(name) for run in runs):
            print(f"{name:20}" + "".join(f"{run.get(name, 0):>14,}" for run in runs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
