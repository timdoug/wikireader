#!/usr/bin/env python3
"""Boot the KV260 machine with slirp and fetch a page from the host.

    net-test.py [--kernel VMLINUX] [--dtb DTB] [--disk IMAGE]

An HTTP server on the host's loopback serves a page with a random token;
it is reached from the guest at 10.0.2.2, slirp's host address, by nettest,
and the test passes when the token comes back on the console. The guest
then powers off through the syscon register. The disk is written to, so
pass a copy.
"""
import argparse
import http.server
import os
import secrets
import select
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARTIFACTS = ROOT / "linux/artifacts/kv260"
PROMPT = b"/ # "
TIMEOUT = 600


def serve(directory):
    handler = lambda *a: http.server.SimpleHTTPRequestHandler(
        *a, directory=directory)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=ARTIFACTS / "vmlinux")
    ap.add_argument("--dtb", default=ARTIFACTS / "kv260.dtb")
    ap.add_argument("--disk", default=ARTIFACTS / "root.img")
    ap.add_argument("--emulator", default=ROOT / "emulator/wremu-kv260",
                    help="another build of wremu-kv260, such as a sanitizer's")
    args = ap.parse_args()

    token = secrets.token_hex(16)
    with tempfile.TemporaryDirectory() as www:
        Path(www, "hello.txt").write_text(f"hello from the host {token}\n")
        server = serve(www)
        port = server.server_address[1]
        emu = subprocess.Popen(
            [str(args.emulator), "-N", "-k", str(args.kernel),
             "-d", str(args.dtb), "-b", str(args.disk)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        out = b""
        deadline = time.monotonic() + TIMEOUT

        def until(marker):
            nonlocal out
            while marker not in out:
                left = deadline - time.monotonic()
                if left <= 0 or emu.poll() is not None:
                    return False
                ready, _, _ = select.select([emu.stdout], [], [], left)
                if ready:
                    chunk = os.read(emu.stdout.fileno(), 65536)
                    if not chunk:
                        return False
                    sys.stdout.buffer.write(chunk)
                    sys.stdout.flush()
                    out += chunk
            return True

        def send(line):
            if emu.poll() is None:
                emu.stdin.write(line.encode() + b"\n")
                emu.stdin.flush()

        ok = until(PROMPT)
        if ok:
            send(f"nettest 10.0.2.2 {port} /hello.txt")
            ok = until(b"nettest: ") and until(b" bytes in ")
            ok = ok and token.encode() in out
        send("poweroff")
        powered_off = until(b"kv260: stopped (power off)")
        try:
            emu.wait(timeout=30)
        except subprocess.TimeoutExpired:
            emu.kill()
            emu.wait()
        powered_off = powered_off and emu.returncode == 0
        server.shutdown()
        print(f"\nemulator exit status {emu.returncode}")

    if ok and powered_off:
        print("\nKV260 network test passed: the host's page arrived "
              "through virtio-net and slirp, and the guest powered off.")
        return 0
    print("\nKV260 network test FAILED", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
