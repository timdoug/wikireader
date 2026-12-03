#!/usr/bin/env python3
"""Run the MAME WikiReader headless with a time limit; extra args pass through.

The boot ROM is s1c33e07_boot.bin (BOOTROM; default WORK/roms/wikireader,
a dump from romdump/).  The FLASH is make-flash.py's, built fresh for the
run, unless FLASH names an image or says "stock" for the dump in
WORK/roms/wikireader/flash_rev3.bin; MAME reports a checksum mismatch for
anything but the dump, which is expected.  Each run gets its own rompath
holding those two.

WORK (default /tmp/c33mame) holds the card image (CARD, a raw FAT image
padded to a multiple of 1024 blocks) and snapshots.  SERIAL=terminal lets
natkeyboard type at the console; the default null modem writes
WORK/console.txt.  LIMIT is seconds.
"""
import os, shutil, subprocess, sys, tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[3]
WORK = Path(os.environ.get("WORK", "/tmp/c33mame"))
roms = Path(tempfile.mkdtemp(prefix="wikireader-roms-"))
(roms / "wikireader").mkdir()
bootrom = Path(os.environ.get("BOOTROM", WORK / "roms/wikireader/s1c33e07_boot.bin"))
if not bootrom.exists():
    sys.exit(f"no boot ROM at {bootrom}: copy a romdump/dumps/boot*.rom there or set BOOTROM")
shutil.copy(bootrom, roms / "wikireader/s1c33e07_boot.bin")
flash = os.environ.get("FLASH", "make")
if flash == "make":
    subprocess.run([sys.executable, str(ROOT / "samo-lib/mbr/make-flash.py"), str(roms / "wikireader/flash_rev3.bin")],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
else:
    shutil.copy(WORK / "roms/wikireader/flash_rev3.bin" if flash == "stock" else flash, roms / "wikireader/flash_rev3.bin")
base = [str(ROOT / "mame/wikireader"), "wikireader", "-rompath", str(roms),
        "-hard", os.environ.get("CARD", str(WORK / "card.hd")), "-serial", os.environ.get("SERIAL", "null_modem"),
        *(["-bitb", str(WORK / "console.txt")] if os.environ.get("SERIAL", "null_modem") == "null_modem" else []), "-video", "none", "-window", "-nomaximize", "-sound", "none", "-nothrottle",
        "-skip_gameinfo", "-snapshot_directory", str(WORK / "snap")]
open(str(WORK / "console.txt"), "w").close()
# a fresh configuration directory: MAME saves settings such as the board
# revision between runs, and a run must not inherit them
cfg = tempfile.mkdtemp(prefix="wikireader-cfg-")
base += ["-cfg_directory", cfg, "-nvram_directory", os.environ.get("NVRAM", cfg)]
# CONSOLE_BAUD: the console device's rate, which it reads at reset (Grifo and
# NuttX use 57600, Linux 115200)
RATES = {"9600": 7, "19200": 9, "38400": 11, "57600": 12, "115200": 13}
if os.environ.get("CONSOLE_BAUD"):
    rate = RATES[os.environ["CONSOLE_BAUD"]]
    device = os.environ.get("SERIAL", "null_modem")
    ports = "".join(
        f'            <port tag=":serial:{device}:{name}" type="CONFIG" mask="255" defvalue="12" value="{rate}" />\n'
        for name in ("RS232_TXBAUD", "RS232_RXBAUD"))
    with open(os.path.join(cfg, "wikireader.cfg"), "w") as f:
        f.write('<?xml version="1.0"?>\n<mameconfig version="10">\n    <system name="wikireader">\n'
                f'        <input>\n{ports}        </input>\n    </system>\n</mameconfig>\n')
try:
    r = subprocess.run(base + sys.argv[1:], timeout=int(os.environ.get("LIMIT", "120")), capture_output=True, text=True, errors="replace")
    print(r.stdout[-3000:], r.stderr[-3000:])
except subprocess.TimeoutExpired as e:
    print("TIMEOUT", (e.stdout or b"")[-2000:], (e.stderr or b"")[-2000:])
finally:
    shutil.rmtree(roms, ignore_errors=True)
    shutil.rmtree(cfg, ignore_errors=True)
