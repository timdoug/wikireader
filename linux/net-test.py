#!/usr/bin/env python3
"""Boot Linux through MBR -> Grifo -> init.app -> linux.app in wremu with the
Ethernet MAC of the FPGA boards attached (WREMU_ETHERNET=1) and use the
network: the DHCP lease from rcS, a ping of the host, and wget of a page and
of a 1 MiB file from an HTTP server on the loopback of the host, reached
from the guest at 10.0.2.2, then of a page over TLS (a certificate made
with the openssl program of the host). curl fetches a page over HTTP and,
with that certificate as the trusted one, over TLS, and fails without it.
dbclient runs a command through an sshd of the host, started here on the
loopback with a key pair and a forced command of this test.

    net-test.py [--kernel APP] [--rootfs IMAGE]

In a second boot without the MAC the device tree node stays disabled and
the network programs are not started.
"""
import argparse
import getpass
import hashlib
import http.server
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--kernel", type=Path, default=root / "linux/artifacts/linux.app")
parser.add_argument("--rootfs", type=Path, default=root / "linux/artifacts/linux.img")
parser.add_argument("--output", type=Path, default=root / "linux/artifacts/net-test")
args = parser.parse_args()


def ask(commands, name, ethernet):
    env = dict(os.environ)
    env.pop("WREMU_ETHERNET", None)
    if ethernet:
        env["WREMU_ETHERNET"] = "1"
    run = subprocess.run(
        [sys.executable, str(root / "linux/ask-app.py"), "--kernel", str(args.kernel),
         "--rootfs", str(args.rootfs), "--output", str(args.output / name),
         "--cycles", "8000000000", commands],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    text = (args.output / name / "serial.log").read_text(errors="replace").replace("\r", "")
    if run.returncode:
        raise SystemExit(f"{name}: the boot failed; see {args.output / name / 'serial.log'}")
    return text


failures = []


def check(what, passed):
    print(("ok    " if passed else "FAIL  ") + what)
    if not passed:
        failures.append(what)


token = secrets.token_hex(16)
blob = secrets.token_bytes(1 << 20)
with tempfile.TemporaryDirectory(prefix="wr-net-test-") as www:
    Path(www, "hello.txt").write_text(f"hello from the host {token}\n")
    Path(www, "blob.bin").write_bytes(blob)

    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *a):
            super().__init__(*a, directory=www)

        def log_message(self, *a):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://10.0.2.2:{server.server_address[1]}"

    secret = secrets.token_hex(16)
    Path(www, "tls.txt").write_text(f"hello over TLS {secret}\n")
    with tempfile.TemporaryDirectory(prefix="wr-net-test-key-") as keys:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                        "-subj", "/CN=10.0.2.2", "-addext", "subjectAltName=IP:10.0.2.2",
                        "-keyout", f"{keys}/key.pem",
                        "-out", f"{www}/ca.pem"], check=True, capture_output=True)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(f"{www}/ca.pem", f"{keys}/key.pem")
    secure = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    secure.socket = context.wrap_socket(secure.socket, server_side=True)
    threading.Thread(target=secure.serve_forever, daemon=True).start()
    tls = f"https://10.0.2.2:{secure.server_address[1]}"
    curl_token = secrets.token_hex(16)
    Path(www, "curl.txt").write_text(f"curl page {curl_token}\n")
    Path(www, "curl-tls.txt").write_text(f"curl over TLS {curl_token}\n")

    # sshd as the user of this test, on the loopback only: one key, made
    # here and fetched by the guest over HTTP, and one command.
    ssh_token = secrets.token_hex(16)
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        ssh_port = probe.getsockname()[1]
    ssh_dir = tempfile.TemporaryDirectory(prefix="wr-net-test-ssh-")
    for key in (f"{ssh_dir.name}/host", f"{www}/id"):
        subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", key], check=True)
    Path(www, "id.pub").rename(Path(ssh_dir.name, "authorized_keys"))
    Path(ssh_dir.name, "sshd_config").write_text(
        f"ListenAddress 127.0.0.1\nPort {ssh_port}\nHostKey {ssh_dir.name}/host\n"
        f"AuthorizedKeysFile {ssh_dir.name}/authorized_keys\nPidFile {ssh_dir.name}/pid\n"
        "StrictModes no\nUsePAM no\nPasswordAuthentication no\n"
        "KbdInteractiveAuthentication no\n"
        f"ForceCommand echo ssh answer {ssh_token} $SSH_ORIGINAL_COMMAND\n")
    sshd = subprocess.Popen(["/usr/sbin/sshd", "-D", "-e", "-f", f"{ssh_dir.name}/sshd_config"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # The date of the host, for the validity period of the certificate: the
    # checks then pass whether or not ntpd has reached a server.
    text = ask(f"date -s @{int(time.time())} > /dev/null; "
               "dmesg | grep ethoc; ip addr show eth0; ip route; cat /etc/resolv.conf; "
               f"ping -c 3 10.0.2.2; wget -q -O - {url}/hello.txt; "
               "read a b < /proc/uptime; echo began $a; "
               f"wget -q -O /tmp/blob.bin {url}/blob.bin; "
               "read a b < /proc/uptime; echo ended $a; md5sum /tmp/blob.bin; "
               f"wget -q -O - https://10.0.2.2:{secure.server_address[1]}/tls.txt; "
               "read a b < /proc/uptime; echo secure $a; "
               f"curl -sS {url}/curl.txt; wget -q -O /tmp/ca.pem {url}/ca.pem; "
               "read a b < /proc/uptime; echo curl0 $a; "
               f"curl -sS --cacert /tmp/ca.pem {tls}/curl-tls.txt; "
               "read a b < /proc/uptime; echo curl1 $a; "
               f"curl -sS {tls}/curl-tls.txt; echo untrusted $?; "
               f"wget -q -O /tmp/id {url}/id; "
               "dropbearconvert openssh dropbear /tmp/id /tmp/id.db; "
               "read a b < /proc/uptime; echo ssh0 $a; "
               f"dbclient -y -y -i /tmp/id.db -p {ssh_port} {getpass.getuser()}@10.0.2.2 "
               "from the guest < /dev/null; "
               "read a b < /proc/uptime; echo ssh1 $a; "
               "ps | grep -e [u]dhcpc -e [n]tpd", "ethernet", True)
    server.shutdown()
    secure.shutdown()
    sshd.terminate()
    sshd.wait()
    ssh_dir.cleanup()

check("link up at 100 Mbit/s, full duplex", "Link is Up - 100Mbps/Full" in text)
check("DHCP lease 10.0.2.15", "inet 10.0.2.15/24" in text)
check("default route through 10.0.2.2", "default via 10.0.2.2 dev eth0" in text)
check("name server from the lease", "nameserver 10.0.2.3" in text)
check("three of three pings answered", "3 packets transmitted, 3 packets received" in text)
check("page fetched from the host", f"hello from the host {token}" in text)
check("1 MiB file fetched intact", hashlib.md5(blob).hexdigest() in text)
check("page fetched over TLS", f"hello over TLS {secret}" in text)
check("curl: page over HTTP", f"curl page {curl_token}" in text)
check("curl: page over TLS with the certificate trusted",
      text.count(f"curl over TLS {curl_token}") == 1)
check("curl: an untrusted certificate is refused", "untrusted 60" in text)
check("dbclient: command run through sshd of the host",
      f"ssh answer {ssh_token} from the guest" in text)
check("udhcpc and ntpd running", "udhcpc -i eth0" in text and "ntpd -p" in text)
took = re.search(r"^began ([\d.]+)$.*^ended ([\d.]+)$", text, re.M | re.S)
if took:
    seconds = float(took.group(2)) - float(took.group(1))
    print(f"      1 MiB in {seconds:.2f} s, {8 * 1.048576 / seconds:.2f} Mbit/s")
took = re.search(r"^ended ([\d.]+)$.*^secure ([\d.]+)$", text, re.M | re.S)
if took:
    print(f"      page over TLS in {float(took.group(2)) - float(took.group(1)):.2f} s")
for what, first, last in (("curl page over TLS", "curl0", "curl1"),
                          ("dbclient command", "ssh0", "ssh1")):
    took = re.search(rf"^{first} ([\d.]+)$.*^{last} ([\d.]+)$", text, re.M | re.S)
    if took:
        print(f"      {what} in {float(took.group(2)) - float(took.group(1)):.2f} s")
frames = re.search(r"--- ethernet: .* ---", text)
if frames:
    print("      " + frames.group(0))

text = ask("ls /sys/class/net; ps | grep -e [u]dhcpc -e [n]tpd; echo status $?", "plain", False)
check("without the MAC: eth0 absent", "eth0" not in text and "ethoc" not in text)
check("without the MAC: network programs not started",
      "udhcpc -i" not in text and "status 1" in text)

if failures:
    raise SystemExit(f"{len(failures)} of the network checks failed")
print("NETWORK PASS")
