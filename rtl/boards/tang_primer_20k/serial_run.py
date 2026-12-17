#!/usr/bin/env python3
"""Load a bitstream into the Dock and capture the serial port.

The port is opened and set to raw 8N1 at the requested speed, the speed is
read back, and only then is the bitstream loaded with openFPGALoader. The
capture ends when the --until pattern appears or after --seconds.
"""
import argparse
import os
import re
import select
import subprocess
import sys
import termios
import time
import tty

SPEEDS = {9600: termios.B9600, 38400: termios.B38400, 57600: termios.B57600,
          115200: termios.B115200}


def open_port(path, speed):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    tty.setraw(fd)
    attrs = termios.tcgetattr(fd)
    attrs[2] = (attrs[2] & ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)) \
        | termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[4] = attrs[5] = SPEEDS[speed]
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    check = termios.tcgetattr(fd)
    if check[4] != SPEEDS[speed] or check[5] != SPEEDS[speed]:
        raise SystemExit(f'{path} did not take {speed} baud')
    return fd


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bitstream', nargs='?', help='load this first; omit to only capture')
    parser.add_argument('--port', default='/dev/cu.usbserial-1101')
    parser.add_argument('--speed', type=int, default=57600)
    parser.add_argument('--seconds', type=float, default=10)
    parser.add_argument('--until', help='stop when this regular expression matches')
    parser.add_argument('--send', help='text to send after loading (\\r for Enter)')
    parser.add_argument('--send-after', help='send only after this regular expression matches')
    parser.add_argument('--out', help='also write the capture here')
    args = parser.parse_args()

    fd = open_port(args.port, args.speed)
    if args.bitstream:
        subprocess.run(['openFPGALoader', '-b', 'tangprimer20k', '-m', args.bitstream],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    data = b''
    sent = args.send is None
    deadline = time.monotonic() + args.seconds
    until = re.compile(args.until.encode()) if args.until else None
    after = re.compile(args.send_after.encode()) if args.send_after else None
    while time.monotonic() < deadline:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if ready:
            try:
                data += os.read(fd, 4096)
            except BlockingIOError:
                pass
        if not sent and (after is None or after.search(data)):
            os.write(fd, args.send.encode().decode('unicode_escape').encode('latin-1'))
            sent = True
        if until and until.search(data):
            break
    os.close(fd)
    if args.out:
        open(args.out, 'wb').write(data)
    sys.stdout.write(data.decode('latin-1').replace('\r', ''))
    if until and not until.search(data):
        sys.exit(1)


if __name__ == '__main__':
    main()
