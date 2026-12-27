"""Check the Primer 20K DDR bank settings and reproduce hard PHY fuse measurements."""

import hashlib
import json
import os
import re
from collections import Counter
import subprocess
import sys
from importlib.resources import files
from pathlib import Path

from apycula import bitmatrix, bslib, chipdb


def bitmap(path):
    return bslib.read_bitstream(path)[0]


def tile_offset(db, row, col):
    y = sum(db[r, 0].height for r in range(row))
    x = sum(db[0, c].width for c in range(col))
    return y, x


def check_vref(db, bits, with_control_bank=False):
    # All set fuses in each bank's BANK table in Gowin's SSTL15 reference.
    banks = [(5, 0, 5, 14), (4, 55, 62, 14)]
    if with_control_bank:
        banks.append((6, 0, 5, 0))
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


def check_lite(db, bits, mode):
    wikireader = mode == 'wikireader'
    top = {'wikireader': 'wikireader_primer20k_ddr3', 'bench': 'primer_ddr3_bench',
           'lite': 'usb_ddr3_top'}[mode]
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


REFERENCE_TCL = """\
set_device -name GW2A-18C GW2A-LV18PG256C8/I7
set_option -top_module ddr3_top
set_option -use_sspi_as_gpio 1
set_option -verilog_std sysv2017
set_option -output_base_name demo
foreach f {gowin_rpll.v uart_tx_V2.v ddr3_top.v} {
    add_file -type verilog ../$f
}
add_file -type verilog ddr3_controller.v
add_file -type cst ../pins.cst
add_file -type sdc ../ddr3.sdc
run all
"""


def reference_build(name, source):
    directory = Path(name)
    directory.mkdir(exist_ok=True)
    (directory / 'ddr3_controller.v').write_text(source)
    (directory / 'build.tcl').write_text(REFERENCE_TCL)
    log = directory / 'build.log'
    with log.open('w') as out:
        result = subprocess.run([os.environ.get('GW_SH', 'gw_sh'), 'build.tcl'],
                                cwd=directory, stdout=out, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit(f"Gowin failed building {name}. See {log.resolve()}")
    return bitmap(directory / 'impl/pnr/demo.fs')


def check_reference(db):
    source = Path('ddr3_controller.v').read_text()
    baseline = reference_build('baseline', source)
    probes = []
    for lane, col in enumerate((10, 45)):
        original = '.DQS_MODE("X4"), .HWL("false")'
        changed = f'.DQS_MODE("X4"), .HWL(i0 == {lane} ? "true" : "false")'
        probes.append((f'dqs{lane}-hwl', original, changed, 54, col, 27, 42))
    for bit, setting in enumerate(('100', '111', '001')):
        probes.append((f'dll-scale{bit}', '.CODESCAL("101")', f'.CODESCAL("{setting}")',
                       54, 55, 2 - bit, 67))
    for name, original, changed, row, col, r, c in probes:
        if source.count(original) != 1:
            raise SystemExit(f"Expected one {original} in the pinned controller source")
        variant = reference_build(name, source.replace(original, changed))
        ys, xs = bitmatrix.nonzero(bitmatrix.xor(baseline, variant))
        y, x = tile_offset(db, row, col)
        if len(ys) != 1 or (ys[0], xs[0]) != (y + r, x + c):
            raise SystemExit(f"{name} didn't give the expected single-bit delta ({len(ys)} changed)")
        print(f"{name} changed only tile ({row}, {col}), bit ({r}, {c})", flush=True)


if __name__ == '__main__':
    db = chipdb.load_chipdb(files('apycula').joinpath('GW2A-18C.msgpack.xz'))
    if sys.argv[1:] == ['reference']:
        check_reference(db)
    elif len(sys.argv) == 3 and sys.argv[1] in ('vref', 'lite', 'wikireader', 'bench'):
        bits = bitmap(sys.argv[2])
        check_vref(db, bits, with_control_bank=sys.argv[1] != 'vref')
        if sys.argv[1] != 'vref':
            check_lite(db, bits, sys.argv[1])
    else:
        raise SystemExit("Usage: ddr3_fuses.py reference | {vref,lite,wikireader,bench} BITSTREAM")
