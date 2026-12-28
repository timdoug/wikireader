#!/usr/bin/env python3
"""Boot Linux through MBR -> Grifo -> init.app -> linux.app in wremu as an
FPGA board with the Ethernet MAC, the 1024x768 output and 128 MiB
(WREMU_ETHERNET=1, WREMU_VIDEO=1024x768, --ram-mib 128) and browse with
Dillo: `startx dillo` on a page of an HTTP server on the loopback of the
host, with a PNG and a JPEG image, then a tap on the link of the page, then
a second Dillo on a file: URL, which dpid and the file plugin serve.

    browser-test.py [--kernel APP] [--rootfs IMAGE]

The run ends on the cycle budget with the browser on the display, so
screen.pgm in the output directory is the full frame.
"""
import argparse
import base64
import http.server
import importlib.util
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import zlib

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--kernel", type=Path, default=root / "linux/artifacts/linux.app")
parser.add_argument("--rootfs", type=Path, default=root / "linux/artifacts/linux.img")
parser.add_argument("--output", type=Path, default=root / "linux/artifacts/browser-test")
args = parser.parse_args()
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)


def png(width, height, pixel):
    """An RGB PNG of pixel(x, y) triples."""
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data)))
    rows = b"".join(b"\0" + bytes(c for x in range(width) for c in pixel(x, y))
                    for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


# A 40x24 gray ramp, as a JPEG.
JPEG = base64.b64decode("""
/9j/4AAQSkZJRgABAQAASABIAAD/4QBMRXhpZgAATU0AKgAAAAgAAYdpAAQAAAABAAAAGgAAAAAA
A6ABAAMAAAABAAEAAKACAAQAAAABAAAAKKADAAQAAAABAAAAGAAAAAD/7QA4UGhvdG9zaG9wIDMu
MAA4QklNBAQAAAAAAAA4QklNBCUAAAAAABDUHYzZjwCyBOmACZjs+EJ+/8AAEQgAGAAoAwEiAAIR
AQMRAf/EAB8AAAEFAQEBAQEBAAAAAAAAAAABAgMEBQYHCAkKC//EALUQAAIBAwMCBAMFBQQEAAAB
fQECAwAEEQUSITFBBhNRYQcicRQygZGhCCNCscEVUtHwJDNicoIJChYXGBkaJSYnKCkqNDU2Nzg5
OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6g4SFhoeIiYqSk5SVlpeYmZqio6Slpqeo
qaqys7S1tre4ubrCw8TFxsfIycrS09TV1tfY2drh4uPk5ebn6Onq8fLz9PX29/j5+v/EAB8BAAMB
AQEBAQEBAQEAAAAAAAABAgMEBQYHCAkKC//EALURAAIBAgQEAwQHBQQEAAECdwABAgMRBAUhMQYS
QVEHYXETIjKBCBRCkaGxwQkjM1LwFWJy0QoWJDThJfEXGBkaJicoKSo1Njc4OTpDREVGR0hJSlNU
VVZXWFlaY2RlZmdoaWpzdHV2d3h5eoKDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5
usLDxMXGx8jJytLT1NXW19jZ2uLj5OXm5+jp6vLz9PX29/j5+v/bAEMABAQEBAQEBgQEBgkGBgYJ
DAkJCQkMDwwMDAwMDxIPDw8PDw8SEhISEhISEhUVFRUVFRkZGRkZHBwcHBwcHBwcHP/bAEMBBAUF
BwcHDAcHDB0UEBQdHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0dHR0d
HR0dHf/dAAQAA//aAAwDAQACEQMRAD8A+LNB/hr2nQf4a8W0H+GvadB/hoA9o0H+GvadB/hrxbQf
4a9p0H+GgD2jQf4a6+uQ0H+GuvoA/9D4s0H+GvadB/hrxbQf4a9p0H+GgD2jQf4a9p0H+GvFtB/h
r2nQf4aAPaNB/hrr65DQf4a6+gD/2Q==
""")

# The link is alone on the first line of the page, in the largest heading,
# so the taps below land on it.
PAGES = {
    "/page.html": (b"text/html", b"""<!DOCTYPE html>
<html><head><title>Browser test</title></head><body>
<h1><a href="second.html">Second page of the browser test</a></h1>
<p>A paragraph with <b>bold</b> text and <code>monospace text</code>.</p>
<table border="1"><tr><th>Part</th><th>Clock</th></tr>
<tr><td>S1C33E07</td><td>60 MHz</td></tr></table>
<p><img src="rings.png" width="200" height="120" alt="rings">
<img src="ramp.jpg" width="200" height="120" alt="ramp"></p>
</body></html>
"""),
    "/second.html": (b"text/html", b"<html><body><h1>Second page</h1></body></html>\n"),
    "/rings.png": (b"image/png", png(200, 120, lambda x, y: (
        (127 + ((x - 100) ** 2 + (y - 60) ** 2) // 8 % 128,) * 3))),
    "/ramp.jpg": (b"image/jpeg", JPEG),
}
requests = []


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        requests.append(self.path)
        kind, body = PAGES.get(self.path, (b"text/plain", b"not here\n"))
        self.send_response(200 if self.path in PAGES else 404)
        self.send_header("Content-Type", kind.decode())
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
port = server.server_address[1]
threading.Thread(target=server.serve_forever, daemon=True).start()

spec = importlib.util.spec_from_file_location("wr_app", root / "linux/app-test.py")
app = importlib.util.module_from_spec(spec)
spec.loader.exec_module(app)
fat = app.load_fat_helper(root)
files = {name: app.require(path).read_bytes() for name, path in {
    "kernel.elf": root / "samo-lib/grifo/grifo.elf",
    "init.app": root / "samo-lib/grifo/applications/init/init.app",
    "linux.app": args.kernel, "linux.img": args.rootfs,
    "linux.ico": root / "linux/artifacts/linux.ico",
}.items()}
files["init.ini"] = b"linux.ico : linux.app \n" * 2
# The first Dillo is on the display for the taps, 100 s. The stack of a
# program without an MMU starts zeroed, so the lowest byte written is the
# high-water mark of it.
files["brun.sh"] = f"""#!/bin/sh
exec > /mnt/sd/browser.log 2>&1
cat /sys/class/drm/card0-*/modes
startx dillo http://10.0.2.2:{port}/page.html > /tmp/x.log 2>&1 &
n=0
while ! pidof dillo > /dev/null && [ $n -lt 120 ]; do sleep 1; n=$((n + 1)); done
d=$(pidof dillo)
sleep 100
set -- $(cat /proc/$d/stat)
sp=${{28}}
while read range rest; do
    lo=$((0x${{range%-*}})); hi=$((0x${{range#*-}}))
    if [ $sp -ge $lo ] && [ $sp -lt $hi ]; then
        echo STACK $((hi - lo))
        dd if=/proc/$d/mem bs=4096 skip=$((lo / 4096)) count=$(((hi - lo) / 4096)) \\
            2>/dev/null | hexdump -C | head -3
    fi
done < /proc/$d/maps
free
DISPLAY=:0 dillo file:///etc/dillo/ > /tmp/y.log 2>&1 &
n=0
while ! pidof file.dpi > /dev/null && [ $n -lt 60 ]; do sleep 1; n=$((n + 1)); done
sleep 15
ps
cat /tmp/x.log /tmp/y.log
dmesg | grep -i -e "stack overflow" -e oom -e "out of memory"
echo BROWSER-LOG-END
sync
""".encode()
card, flash, uart = (out / name for name in ("card.img", "flash.rom", "uart.in"))
fat.make_image(card, files, 64)
flash.unlink(missing_ok=True)
subprocess.run([sys.executable, str(root / "samo-lib/mbr/make-flash.py"), str(flash)],
               check=True, stdout=subprocess.DEVNULL)
uart.write_text("sh /mnt/sd/brun.sh\n")
(out / "screen.pgm").unlink(missing_ok=True)
# The heading is at 13 to about 450 by 117 to 142 on the 1024x768 screen; a
# tap is in panel coordinates, 240x208. The page is up at about 3.0e9 of
# the cycle count (65 s of guest time), the first tap follows at 4.0e9
# (110 s) and a second at 5.0e9 (127 s) covers a slower start; the guest
# script starts the second Dillo after both.
tap = f"{200 * 240 // 1024},{130 * 208 // 768}"
taps = [arg for at in (4, 5) for arg in ("-T", f"{tap},{at}000000000")]
with (out / "boot.log").open("w") as log:
    subprocess.run([str(app.require(root / "emulator/wremu")), "-n", "9500000000",
                    "--ram-mib", "128", "-T", "40,36,100000000", *taps,
                    "--uart-input", str(uart), "--uart-start", "850000000",
                    "--uart-gap", "200000", "-c", str(card), "-e", str(flash)],
                   cwd=out, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=1800,
                   env={**os.environ, "WREMU_HOLD_MS": "33", "WREMU_ETHERNET": "1",
                        "WREMU_VIDEO": "1024x768"})
server.shutdown()
boot = (out / "boot.log").read_text(errors="replace").replace("\r", "")
data = fat.read_file(card, "browser.log")
text = data.decode(errors="replace") if data else ""
(out / "browser.log").write_text(text)

failures = []


def check(what, passed):
    print(f"{'ok  ' if passed else 'FAIL'}  {what}")
    if not passed:
        failures.append(what)


check("the guest script ran to the end", "BROWSER-LOG-END" in text)
check("the display has the 1024x768 mode", "1024x768" in text)
check("the page and both images were fetched",
      all(path in requests for path in ("/page.html", "/rings.png", "/ramp.jpg")))
check("a tap on the link fetched the second page", "/second.html" in requests)
check("dpid and the file plugin run for a file: URL",
      re.search(r"\sdpid$", text, re.M) is not None and "file.dpi" in text)
check("no stack overflow and no failed allocation",
      not re.search(r"stack overflow|out of memory|oom", text + boot, re.I) and
      "Kernel panic" not in boot and "C33 exception" not in boot)
stack = re.search(r"STACK (\d+)\n(?:0+  (?:00 +)+\|\.+\|\n\*\n)?([0-9a-f]{8})", text)
used = int(stack.group(1)) - (int(stack.group(2), 16) & ~15) if stack else 0
check("the stack of Dillo has room", stack is not None and 0 < used < int(stack.group(1)) // 2)
screen = out / "screen.pgm"
pixels = screen.read_bytes() if screen.exists() else b""
header = b"P5\n1024 768\n255\n"
check("screen.pgm is the 1024x768 frame", pixels.startswith(header) and
      len(pixels) == len(header) + 1024 * 768)
# The window of the second Dillo, 780x580 at the origin: text on white.
black = sum(pixels[len(header) + y * 1024 + x] == 0
            for y in range(100, 560, 4) for x in range(0, 760, 4)) if pixels else 0
check("the browser window shows text on white", 100 < black < 115 * 190 // 4)
if stack:
    print(f"      stack of Dillo: {used // 1024} KB of {int(stack.group(1)) // 1024} KB")
print(f"      requests: {' '.join(requests)}")
if failures:
    raise SystemExit(f"BROWSER FAIL: {len(failures)} of the checks; see {out}")
print(f"BROWSER PASS; screenshot {screen}")
