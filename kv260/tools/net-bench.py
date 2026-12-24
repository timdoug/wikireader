#!/usr/bin/env python3
"""Time C33 Linux wget in both directions over wremu-kv260's virtio-net.

Run with --bench pointing at the MMU build of linux/musl/bench/copy-bench.c.
Each GET downloads a test body into tmpfs. The server verifies every
byte returned by the following POST. Times include the program launch and
file access. Use the same kernel, image and payload for both emulators.
"""
import argparse
import http.server
import re
import statistics
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260-mmu"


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
    ap.add_argument("--bench", type=Path, required=True)
    ap.add_argument("--bytes", type=int, default=262147)
    ap.add_argument("--runs", type=int, default=5, help="pairs after one warmup")
    args = ap.parse_args()
    if not (1 <= args.bytes <= 8 << 20 and 1 <= args.runs <= 100):
        ap.error("use 1 to 8388608 bytes and 1 to 100 runs")

    with tempfile.TemporaryDirectory() as tmp, \
            http.server.ThreadingHTTPServer(("127.0.0.1", 0), Transfer) as server:
        # BusyBox --post-file expects text.
        row = bytes(33 + i % 94 for i in range(4093))
        server.payload = (row * (args.bytes // len(row) + 1))[:args.bytes]
        server.checked = 0
        url = f"http://10.0.2.2:{server.server_port}"
        script = Path(tmp, "transfer.sh")
        script.write_text(f"""set -e
ifconfig eth0 10.0.2.15 netmask 255.255.255.0 up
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
                "--dtb", args.dtb, "--disk", args.disk, "--slirp",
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
    print(f"{server.checked} round trips of {args.bytes} bytes checked")
    for name, data in (("GET", times[2::2]), ("POST", times[3::2])):
        print(f"{name} median {statistics.median(data):.3f} ms "
              f"({min(data):.3f} to {max(data):.3f} ms)")


if __name__ == "__main__":
    main()
