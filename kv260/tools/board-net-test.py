#!/usr/bin/env python3
"""Test the network of the C33 Linux machine on the board, as root.

    board-net-test.py --disk IMAGE [--kernel VMLINUX] [--dtb DTB]
                      [--daemon PROGRAM] [--tap TAP] [--mib N]
                      [--internet HOST] [--timeout SECONDS]

TAP is an interface that is up, with an IPv4 address and a DHCP server, such
as the shared NetworkManager connection of kv260/README.md. IMAGE is the
root image of linux/buildroot/kv260-mmu.fragment; a copy is booted. The
test passes when:

- the guest gets a lease from the DHCP server;
- the guest and the board ping each other without loss, the board with
  1400-byte packets as fast as the answers arrive;
- wget fetches N MiB of random text from the board, and posts it back, with
  the same SHA-256;
- with --internet, HOST is resolved and http://HOST/ is fetched;
- the guest powers off.
"""
import argparse
import base64
import hashlib
import http.server
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"


def tap_address(tap):
    out = subprocess.run(["ip", "-4", "-o", "address", "show", "dev", tap],
                         capture_output=True, text=True).stdout
    found = re.search(r"inet ([\d.]+)/", out)
    if not found:
        sys.exit(f"board-net-test: {tap} has no IPv4 address")
    return found[1]


def serve(address, data, posted):
    class Handler(http.server.BaseHTTPRequestHandler):
        def reply(self, body):
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            self.reply(data)

        def do_POST(self):
            body = self.rfile.read(int(self.headers["Content-Length"]))
            posted.append(hashlib.sha256(body).hexdigest())
            self.reply(b"ok\n")

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer((address, 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


class Guest:
    def __init__(self, command, timeout):
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT)
        self.deadline = time.monotonic() + timeout
        self.out = b""
        self.commands = 0

    def until(self, pattern, start=0):
        while not re.search(pattern, self.out[start:]):
            left = self.deadline - time.monotonic()
            if left <= 0:
                return False
            if select.select([self.process.stdout], [], [], left)[0]:
                chunk = os.read(self.process.stdout.fileno(), 65536)
                if not chunk:
                    return False
                self.out += chunk
        return True

    def send(self, line):
        if self.process.poll() is None:
            self.process.stdin.write(line.encode() + b"\n")
            self.process.stdin.flush()

    def run(self, line):
        """The exit status and the output of a shell command."""
        self.commands += 1
        start = len(self.out)
        # The echoed command holds "$?", not a digit.
        self.send(f"{line}; echo status{self.commands}=$?")
        marker = rb"status%d=(\d+)" % self.commands
        if not self.until(marker, start):
            return None, self.out[start:].decode(errors="replace")
        text = self.out[start:].replace(b"\r", b"")
        return int(re.search(marker, text)[1]), text.decode(errors="replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--disk", default=ARTIFACTS / "linux.img")
    ap.add_argument("--daemon", default="/usr/local/bin/c33-linuxd")
    ap.add_argument("--tap", default="c33tap0")
    ap.add_argument("--mib", type=int, default=16,
                    help="the size of the transfers; the guest keeps the "
                    "file in RAM")
    ap.add_argument("--internet", metavar="HOST")
    ap.add_argument("--timeout", type=int, default=120)
    args = ap.parse_args()

    address = tap_address(args.tap)
    # Text: the wget of BusyBox posts a file up to the first zero byte.
    data = base64.b64encode(os.urandom((args.mib << 20) // 4 * 3))
    digest = hashlib.sha256(data).hexdigest()
    posted, failures = [], []

    def check(name, ok, detail=""):
        print(f"{'PASS' if ok else 'FAIL'}: {name} {detail}".rstrip(),
              flush=True)
        if not ok:
            failures.append(name)
        return ok

    server = serve(address, data, posted)
    url = f"http://{address}:{server.server_address[1]}/data"
    with tempfile.TemporaryDirectory() as work:
        disk = Path(work, "root.img")
        shutil.copyfile(args.disk, disk)
        guest = Guest([str(args.daemon), "-x", "-t", args.tap,
                       "-k", str(args.kernel), "-d", str(args.dtb),
                       "-b", str(disk)], args.timeout)
        if check("boot to the shell", guest.until(rb"/ # ")):
            status, out = guest.run(
                "n=0; until ip -4 addr show dev eth0 | grep inet; do "
                "n=$((n+1)); [ $n -lt 30 ] || break; sleep 1; done; "
                "ip route | grep default")
            lease = re.search(r"inet ([\d.]+)/", out)
            if check("DHCP lease", status == 0 and lease,
                     lease[1] if lease else out):
                transfers(guest, check, address, url, digest, posted,
                          lease[1], args)
        guest.send("poweroff")
        check("power off", guest.until(rb"stopped \(power off\)"))
        try:
            guest.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            guest.process.kill()
            guest.process.wait()
        stopped = re.search(rb"stopped.*", guest.out)
        errors = re.search(rb"(\d+) AXI errors", guest.out)
        check("AXI errors", errors and errors[1] == b"0",
              stopped[0].decode().strip() if stopped else "")
    server.shutdown()
    print("\nKV260 board network test "
          + ("FAILED: " + ", ".join(failures) if failures else "passed"))
    return 1 if failures else 0


def transfers(guest, check, address, url, digest, posted, lease, args):
    status, out = guest.run(f"ping -c 10 -i 0.1 {address}")
    check("ping from the guest", status == 0 and " 0% packet loss" in out,
          "".join(re.findall(r"round-trip.*", out)))
    ping = subprocess.run(["ping", "-q", "-f", "-c", "2000", "-s", "1400",
                           lease], capture_output=True, text=True)
    check("flood ping to the guest", " 0% packet loss" in ping.stdout,
          "".join(re.findall(r"rtt.*", ping.stdout)))

    size = args.mib << 20
    start = time.monotonic()
    status, out = guest.run(f"wget -q -O /tmp/data {url}")
    seconds = time.monotonic() - start
    _, digests = guest.run("sha256sum /tmp/data")
    check("wget", status == 0 and digest in digests,
          f"{size / seconds / 1e6:.1f} MB/s to a file in RAM")
    start = time.monotonic()
    status, out = guest.run(f"wget -q -O - --post-file /tmp/data {url}")
    seconds = time.monotonic() - start
    check("wget --post-file", status == 0 and posted == [digest],
          f"{size / seconds / 1e6:.1f} MB/s")
    guest.run("rm /tmp/data")

    if args.internet:
        status, out = guest.run(f"nslookup {args.internet}")
        check(f"name lookup of {args.internet}", status == 0,
              "" if status == 0 else out)
        status, out = guest.run(
            f"wget -T 20 -q -O /tmp/page http://{args.internet}/ && "
            "echo size=$(wc -c < /tmp/page)")
        found = re.search(r"size=(\d+)", out)
        check(f"http://{args.internet}/", status == 0 and found,
              f"{found[1]} bytes" if found else out)


if __name__ == "__main__":
    sys.exit(main())
