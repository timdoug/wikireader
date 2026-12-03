#!/usr/bin/env python3
"""linux/boot-test.sh on the MAME WikiReader.

Builds the boot test's card (Grifo as kernel.elf, init.app, linux.app from a
single-entry init.ini) from a fresh linux.img, boots it through the MBR
flash, drives it with linux.lua and applies boot-test.sh's guest checks,
read from the script itself.  Its `--- ... ---` lines are wremu's exit
statistics and its MCLK latency stamps wremu's annotations; neither exists
here.  WORK as for run.py; LIMIT is host seconds.
"""
import importlib.util, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
WORK = Path(os.environ.get("WORK", "/tmp/c33mame"))
card = WORK / "linux-test.hd"
console = WORK / "linux-test.bytes"
screen = WORK / "linux-test.pgm"

spec = importlib.util.spec_from_file_location("wr_fat_fixture", ROOT / "emulator/tools/mem_dma_bench/run.py")
fat = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fat)
files = {
    "kernel.elf": ROOT / "samo-lib/grifo/grifo.elf",
    "init.app": ROOT / "samo-lib/grifo/applications/init/init.app",
    "linux.app": Path(os.environ.get("KERNEL", ROOT / "linux/artifacts/linux.app")),
    "linux.img": Path(os.environ.get("ROOTFS", ROOT / "linux/artifacts/linux.img")),
    "linux.ico": ROOT / "linux/artifacts/linux.ico",
}
files = {name: path.read_bytes() for name, path in files.items()}
files["init.ini"] = b"linux.ico : linux.app loglevel=7 wr.selftest\n"
card.unlink(missing_ok=True)
fat.make_image(card, files, 64)
for name, data in files.items():
    if fat.read_file(card, name) != data:
        sys.exit(f"card did not read back {name}")
# MAME's SDHC model wants a multiple of 1024 blocks
blocks = -(-card.stat().st_size // 512)
with open(card, "r+b") as f:
    f.truncate(-(-blocks // 1024) * 1024 * 512)

for path in (console, screen):
    path.unlink(missing_ok=True)
env = dict(os.environ, CARD=str(card), SERIAL="terminal", CONSOLE_BAUD="115200",
           CONSOLE=str(console), SCREEN=str(screen), UNTIL=os.environ.get("UNTIL", "120"),
           LIMIT=os.environ.get("LIMIT", "1500"))
subprocess.run([sys.executable, HERE / "run.py", "-autoboot_script", HERE / "linux.lua", "-seconds_to_run", "200"],
               env=env, check=True, stdout=subprocess.DEVNULL)

script = (ROOT / "linux/boot-test.sh").read_text()
values = dict(re.findall(r'^(\w+)="([^"]+)"', script, re.M) + re.findall(r"^(\w+)='([^']+)'", script, re.M))
log = console.read_bytes().decode("latin-1")
lines = log.replace("\r", "").split("\n")
failed = []
for flag, arg in re.findall(r'! grep (-F|-E)(?: --)? "([^"]+)"', script):
    pattern = values[arg[1:]] if arg.startswith("$") else arg
    if pattern.startswith("--- "):
        continue
    if not (re.search(pattern, log) if flag == "-E" else pattern in log):
        failed.append(pattern)
if values["shell_expected"] not in lines:
    failed.append(values["shell_expected"])
if values["touch_output"] not in lines:
    failed.append("touch keyboard command output")
if not any(re.fullmatch(r"/ # =", line) for line in lines):
    failed.append("'=' from the 123 page")
if re.search(r"mmc[0-9]+: error -[0-9]+ whilst initialising", log):
    failed.append("no MMC initialisation retry")
if "Kernel panic" in log:
    failed.append("no kernel panic")
if subprocess.run([sys.executable, ROOT / "linux/check-sd.py", ROOT / "emulator/tools/mem_dma_bench/run.py", card]).returncode:
    failed.append("linux/check-sd.py")
if not screen.exists():
    failed.append("final screen (linux.lua did not finish)")
elif subprocess.run([sys.executable, ROOT / "linux/check-lcd.py", screen, "--symbols", "--edited"]).returncode:
    failed.append("linux/check-lcd.py")
if failed:
    print("FAILED:", *failed, sep="\n  ")
    sys.exit(1)
print("Full-chain native C33 Linux boot passed in MAME.")
