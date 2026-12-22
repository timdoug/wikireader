#!/usr/bin/env python3
"""Report resource use and clock margins after routing the Primer DDR3 build."""

import argparse
from collections import Counter
import json
from pathlib import Path
import re


def block_owner(name):
    for prefix, label in (
        ("soc.soc.vendor_ram.", "internal RAM"),
        ("soc.soc.stock.boot_io.flash.", "flash"),
        ("soc.soc.stock.boot_rom.", "boot ROM"),
        ("soc.soc.shared_reg_ram.", "shared RAM"),
        ("soc.no_panel.dvi.", "HDMI"),
        ("soc.cache.", "cache"),
    ):
        if name.startswith(prefix):
            return label
    return name


def report(build):
    timing = json.loads((build / "timing.json").read_text())
    cells = json.loads((build / "routed.json").read_text())["modules"]["top"]["cells"]
    usage = timing["utilization"]

    # LUTn and ALUn occupy the same position within a tile. Count the
    # actual locations, including LUTs inserted during placement. The
    # distributed RAM cells already have corresponding LUTs in the netlist.
    positions = set()
    pads = set()
    blocks = Counter()
    for name, cell in cells.items():
        bel = cell["attributes"]["NEXTPNR_BEL"]
        tile, site = bel.split("/")
        match = re.fullmatch(r"(?:LUT|ALU)(\d+)", site)
        if match:
            positions.add((tile, match[1]))
        elif site.startswith("IOB"):
            # nextpnr lists bidirectional buffers separately from IOB.
            pads.add(bel)
        elif site == "BSRAM":
            blocks[block_owner(name)] += 1

    def row(label, resource, used=None):
        if used is None:
            used = usage[resource]["used"]
        total = usage[resource]["available"]
        print(f"{label:24} {used:6} / {total:5}   {used / total:6.1%}")

    print(f"{build} (post-route)")
    row("PLLs", "rPLL")
    row("LUT or ALU positions", "LUT4", len(positions))
    row("  LUTs", "LUT4")
    row("  Carry cells", "ALU")
    row("Flip-flops", "DFF")
    row("I/O pads", "IOB", len(pads))
    row("Distributed RAM", "RAM16SDP4")
    row("Block RAM", "BSRAM")
    print("  " + ", ".join(f"{owner} {n}" for owner, n in blocks.most_common()))
    for kind, info in usage.items():
        if kind.startswith("MULT") and info["used"]:
            row(kind, kind)
    print("\nClock                       Target     Estimate     Margin")
    for clock, values in sorted(timing["fmax"].items()):
        target, achieved = values["constraint"], values["achieved"]
        slack = 1000 / target - 1000 / achieved
        print(f"{clock:24} {target:6.2f} MHz  {achieved:6.2f} MHz  {slack:+6.2f} ns")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", nargs="?", type=Path, default=Path("build/primer-open-ddr3"))
    try:
        report(parser.parse_args().build)
    except FileNotFoundError as error:
        parser.error(f"missing {error.filename}, run make primer-stock-open-ddr3 first")
