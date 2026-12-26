#!/usr/bin/env python3
"""Time C33 Linux wget in both directions over wremu-kv260's virtio-net.

Run with --bench pointing at the MMU build of linux/musl/bench/copy-bench.c.
Each GET downloads a test body into tmpfs. The server verifies every
byte returned by the following POST. Times include the program launch and
file access. Use the same kernel, image and payload for both emulators.
For TAP tests run in a private Linux network namespace with 10.0.2.2/24
or fd00:33::2/64 assigned to the TAP. The default uses loopback through slirp.
"""
import argparse
import http.server
import re
import socket
import statistics
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"


class IPv6Server(http.server.ThreadingHTTPServer):
    address_family = socket.AF_INET6


class Transfer(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/data":
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(self.server.payload)))
        self.end_headers()
        self.wfile.write(self.server.payload)

    def do_POST(self):
        body = self.server.payload
        if (self.path != "/check" or
                self.headers.get("Content-Length") != str(len(body)) or
                self.rfile.read(len(body)) != body):
            self.send_error(400)
            return
        self.server.checked += 1
        self.send_response(200)
        self.send_header("Content-Length", "3")
        self.end_headers()
        self.wfile.write(b"ok\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260")
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--disk", default=ARTIFACTS / "linux.img")
    ap.add_argument("--cpus", choices=("1", "2", "4"),
                    help="emulate and check this many online CPUs in wremu-kv260")
    ap.add_argument("--ram", type=int, help="guest RAM in MiB")
    ap.add_argument("--bench", type=Path, required=True)
    ap.add_argument("--bytes", type=int, default=262147)
    ap.add_argument("--runs", type=int, default=5, help="pairs after one warmup")
    tap = ap.add_mutually_exclusive_group()
    tap.add_argument("--tap", help="require Linux TAP with virtio headers")
    tap.add_argument("--plain-tap", metavar="TAP", help="require ordinary TAP frames")
    ap.add_argument("--ipv6", action="store_true", help="use IPv6 on the private TAP")
    ap.add_argument("--require-large", action="store_true",
                    help="check for large packets in both directions on --tap")
    args = ap.parse_args()
    if not (1 <= args.bytes <= 8 << 20 and 1 <= args.runs <= 100):
        ap.error("use 1 to 8388608 bytes and 1 to 100 runs")

    if args.ipv6 and not (args.tap or args.plain_tap):
        ap.error("--ipv6 requires a TAP")
    if args.require_large and not args.tap:
        ap.error("--require-large requires --tap")
    network = ["--slirp"]
    if args.tap:
        network = ["--tap", args.tap]
    elif args.plain_tap:
        network = ["--plain-tap", args.plain_tap]
    host = "10.0.2.2" if args.tap or args.plain_tap else "127.0.0.1"
    http_host = "10.0.2.2"
    configure = "ifconfig eth0 10.0.2.15 netmask 255.255.255.0 up"
    server_class = http.server.ThreadingHTTPServer
    if args.ipv6:
        server_class = IPv6Server
        host, http_host = "fd00:33::2", "[fd00:33::2]"
        configure = "ifconfig eth0 up\nip -6 addr add fd00:33::15/64 dev eth0\nsleep 2"
    machine = []
    if args.ram is not None:
        machine += ["--ram", str(args.ram)]
    if args.cpus:
        machine += ["--cpus", args.cpus]
        expected = {"1": "0", "2": "0-1", "4": "0-3"}[args.cpus]
        configure = f"""online=$(cat /sys/devices/system/cpu/online)
echo "Online CPUs $online"
test "$online" = "{expected}"
{configure}"""
    with tempfile.TemporaryDirectory() as tmp, \
            server_class((host, 0), Transfer) as server:
        # BusyBox --post-file expects text.
        row = bytes(33 + i % 94 for i in range(4093))
        server.payload = (row * (args.bytes // len(row) + 1))[:args.bytes]
        server.checked = 0
        url = f"http://{http_host}:{server.server_port}"
        script = Path(tmp, "transfer.sh")
        script.write_text(f"""set -e
{configure}
for i in {' '.join(map(str, range(args.runs + 1)))}; do
    /bench 'wget -q -O /tmp/result {url}/data'
    /bench 'wget -q -O /tmp/status --post-file /tmp/result {url}/check'
    grep -qx ok /tmp/status
done
""")
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            test = subprocess.run([
                sys.executable, Path(__file__).with_name("guest-run.py"),
                "--emulator", args.emulator, "--kernel", args.kernel,
                "--dtb", args.dtb, "--disk", args.disk, *machine, *network,
                "--core-time", "--fast-poweroff", "--install", f"{args.bench}:/bench",
                "--install", f"{script}:/transfer.sh", "sh /transfer.sh",
            ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        finally:
            server.shutdown()
    print(test.stdout, end="")
    times = [int(n) / 1e6 for n in re.findall(r"^copy-bench command (\d+) ns$",
                                            test.stdout, re.MULTILINE)]
    if (test.returncode or server.checked != args.runs + 1 or
            len(times) != 2 * server.checked):
        sys.exit("network transfer or byte comparison failed")
    if args.tap and "TAP vnet:" not in test.stdout:
        sys.exit("virtio headers weren't enabled")
    if args.plain_tap and "TAP plain:" not in test.stdout:
        sys.exit("expected ordinary TAP frames")
    if args.require_large:
        large = re.findall(r"\((\d+) large\)", test.stdout)
        if len(large) != 2 or not all(map(int, large)):
            sys.exit("expected at least one large packet in each direction")
    print(f"{server.checked} round trips of {args.bytes} bytes checked")
    for name, data in (("GET", times[2::2]), ("POST", times[3::2])):
        print(f"{name} median {statistics.median(data):.3f} ms "
              f"({min(data):.3f} to {max(data):.3f} ms)")


if __name__ == "__main__":
    main()
