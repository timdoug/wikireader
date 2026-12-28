"""Check the DDR bank and pad settings of a Primer 20K bitstream."""

import hashlib
import json
import re
from collections import Counter
import sys
from importlib.resources import files
from pathlib import Path

from apycula import bslib, chipdb


def bitmap(path):
    return bslib.read_bitstream(path)[0]


def tile_offset(db, row, col):
    y = sum(db[r, 0].height for r in range(row))
    x = sum(db[0, c].width for c in range(col))
    return y, x


def check_vref(db, bits):
    # All set fuses in each bank's BANK table in Gowin's SSTL15 reference.
    banks = [(5, 0, 5, 14), (4, 55, 62, 14), (6, 0, 5, 0)]
    for bank, col, bit_col, start in banks:
        row = 54
        y, x = tile_offset(db, row, col)
        table = db.longval[db[row, col].ttyp]['BANK']
        mask = set().union(*(values for key, values in table.items() if key[0] == bank))
        actual = {(r, c) for r, c in mask if bits[y + r][x + c]}
        expected = {(start + offset, bit_col) for offset in (0, 2, 4, 6, 12)}
        if actual != expected:
            raise SystemExit(f"Bank {bank} differs from the reference at {sorted(actual ^ expected)}")
        print(f"Bank {bank} SSTL15 settings match the reference, including I50")


# Fingerprint only the bits covered by the IOB table for each constrained
# DDR pad. Fabric placement and routing can differ between the two tools.
def pad_digest(db, bits, pins):
    if len({pin for _, pin in pins}) != len(pins):
        raise SystemExit("Repeated physical pad")
    digest = hashlib.sha256()
    for signal, pin in sorted(pins):
        pad, _ = db.pinout['GW2A-18C']['PBGA256'][pin]
        match = re.fullmatch(r'IO([BRTL])(\d+)([AB])', pad)
        side, number, ab = match.groups()
        idx = int(number) - 1
        row, col = {'B': (db.rows - 1, idx), 'T': (0, idx),
                    'L': (idx, 0), 'R': (idx, db.cols - 1)}[side]
        y, x = tile_offset(db, row, col)
        table = db.longval[db[row, col].ttyp]['IOB' + ab]
        mask = sorted(set().union(*table.values()))
        digest.update(f'{signal} {pin} '.encode())
        digest.update(bytes(int(bits[y + r][x + c]) for r, c in mask))
    return digest.hexdigest()


def check_design(db, bits, mode):
    wikireader = mode == 'wikireader'
    top = {'wikireader': 'wikireader_primer20k_ddr3', 'bench': 'primer_ddr3_bench'}[mode]
    cells = json.loads(Path('synth.json').read_text())['modules'][top]['cells']
    counts = Counter(cell['type'] for cell in cells.values())
    if (counts['OSER4'], counts['IDES4']) != (42, 18):
        raise SystemExit("Expected 42 OSER4 and 18 IDES4 blocks")
    plls = []
    for cell in cells.values():
        if cell['type'] == 'rPLL':
            params = cell['parameters']
            if params['FCLKIN'] != '27':
                raise SystemExit("Expected a 27 MHz PLL input")
            plls.append(tuple(int(params[key], 2) for key in
                              ('IDIV_SEL', 'FBDIV_SEL', 'ODIV_SEL', 'DYN_SDIV_SEL')))
    expected = [(3, 28, 4, 2)]
    if wikireader:
        expected.append((0, 11, 2, 2))
    if sorted(plls) != sorted(expected):
        raise SystemExit(f"Unexpected PLL configuration: {plls}")
    if wikireader:
        if counts['CLKDIV'] != 1 or counts['OSER10'] != 4:
            raise SystemExit("Expected one HDMI divider and four TMDS serializers")
        divider = next(c for c in cells.values() if c['type'] == 'CLKDIV')
        serial = cells['cpu_pll']['connections']['CLKOUT']
        pixel = divider['connections']['CLKOUT']
        if divider['parameters']['DIV_MODE'] != '5' or divider['connections']['HCLKIN'] != serial:
            raise SystemExit("Expected HDMI pixel clock at 324 MHz / 5")
        for cell in cells.values():
            if cell['type'] == 'OSER10':
                ports = cell['connections']
                if ports['FCLK'] != serial or ports['PCLK'] != pixel:
                    raise SystemExit("Unexpected TMDS clocks")
    constraints = Path('pins.cst').read_text().replace('"ddr_reset_n"', '"ddr_rst_n"')
    pins = re.findall(r'^IO_LOC "(ddr_[^"]+)" (\w+);', constraints, re.MULTILINE)
    if len(pins) != 47:
        raise SystemExit("Expected 47 DDR pads")
    actual = pad_digest(db, bits, pins)
    if actual != '97c0cb619fe3ab8813a5085a93058901af1bc6c86b4a8283f23d3da80286c96b':
        raise SystemExit(f"DDR pad configuration differs from Gowin 1.9.11.03 ({actual})")
    print("All 47 DDR pad configurations match the reference")
    if wikireader:
        buttons = re.findall(r'^IO_LOC "(button_n[^"]+)" (\w+);', constraints, re.MULTILINE)
        if pad_digest(db, bits, buttons) != '33b4b7f5d0ead83db556e35f3b42fdde481e9a75259258bbf5b34ba8c5e8a62d':
            raise SystemExit("Dock button pads differ from the vendor WikiReader build")
        print("All three Dock button pads match the reference")


if __name__ == '__main__':
    db = chipdb.load_chipdb(files('apycula').joinpath('GW2A-18C.msgpack.xz'))
    if len(sys.argv) != 3 or sys.argv[1] not in ('wikireader', 'bench'):
        raise SystemExit("Usage: ddr3_fuses.py {wikireader,bench} BITSTREAM")
    bits = bitmap(sys.argv[2])
    check_vref(db, bits)
    check_design(db, bits, sys.argv[1])
