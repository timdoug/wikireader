#!/usr/bin/env python3
"""Load a bitstream into the Dock and capture the serial port.

The port is opened and set to raw 8N1 at the requested speed, the speed is
read back, and only then is the bitstream loaded with openFPGALoader. The
capture ends when the --until pattern appears or after --seconds.

With the open BL702 firmware (bl702/) the Dock console is /dev/cu.usbmodem*
and the cable is DirtyJTAG; with the factory firmware they are
/dev/cu.usbserial-1101 and the tangprimer20k board entry. The defaults
follow whichever console is present.
"""
import argparse
import fcntl
import glob
import os
import re
import select
import struct
import subprocess
import sys
import termios
import time
import tty

IOSSIOSPEED = 0x80085402
SPEEDS = {9600: termios.B9600, 38400: termios.B38400, 57600: termios.B57600,
          115200: termios.B115200}


def set_speed(fd, path, speed):
    attrs = termios.tcgetattr(fd)
    attrs[4] = attrs[5] = SPEEDS.get(speed, termios.B57600)
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    if speed not in SPEEDS:
        # A design built for another clock runs the console at a nonstandard
        # rate; macOS sets one only through IOSSIOSPEED.
        fcntl.ioctl(fd, IOSSIOSPEED, struct.pack('L', speed))
    check = termios.tcgetattr(fd)
    if check[4] != speed or check[5] != speed:
        raise SystemExit(f'{path} did not take {speed} baud')


def open_port(path, speed):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    tty.setraw(fd)
    attrs = termios.tcgetattr(fd)
    attrs[2] = (attrs[2] & ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)) \
        | termios.CS8 | termios.CREAD | termios.CLOCAL
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    set_speed(fd, path, speed)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def default_port():
    modems = sorted(glob.glob('/dev/cu.usbmodem*'))
    return modems[0] if modems else '/dev/cu.usbserial-1101'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bitstream', nargs='?', help='load this first; omit to only capture')
    parser.add_argument('--port', default=default_port())
    parser.add_argument('--cable', help='openFPGALoader cable arguments, default from the port')
    parser.add_argument('--speed', type=int, default=57600)
    parser.add_argument('--seconds', type=float, default=10)
    parser.add_argument('--until', help='stop when this regular expression matches')
    parser.add_argument('--send', help='text to send after loading (\\r for Enter)')
    parser.add_argument('--send-after', help='send only after this regular expression matches')
    parser.add_argument('--pace', type=float, default=0,
                        help='seconds between characters sent')
    parser.add_argument('--out', help='also write the capture here')
    parser.add_argument('--stamps', help='write each line here with the host time since the load')
    parser.add_argument('--switch', nargs=2, metavar=('PATTERN', 'SPEED'),
                        help='change the port to SPEED once PATTERN has appeared')
    args = parser.parse_args()

    fd = open_port(args.port, args.speed)
    if args.bitstream:
        cable = args.cable.split() if args.cable else \
            ['-c', 'dirtyJtag'] if 'usbmodem' in args.port else ['-b', 'tangprimer20k']
        subprocess.run(['openFPGALoader', *cable, '-m', args.bitstream],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    data = b''
    out = open(args.out, 'wb', buffering=0) if args.out else None
    sent = args.send is None
    stamps = open(args.stamps, 'w') if args.stamps else None
    start = time.monotonic()
    line = b''
    deadline = time.monotonic() + args.seconds
    until = re.compile(args.until.encode()) if args.until else None
    after = re.compile(args.send_after.encode()) if args.send_after else None
    switch = re.compile(args.switch[0].encode()) if args.switch else None
    while time.monotonic() < deadline:
        ready, _, _ = select.select([fd], [], [], 0.1)
        if ready:
            try:
                chunk = os.read(fd, 4096)
                data += chunk
                if out:
                    out.write(chunk)
                if stamps:
                    for byte in chunk:
                        if byte == 10:
                            text = line.decode('latin-1').strip('\r')
                            stamps.write(f'{time.monotonic() - start:9.3f} {text}\n')
                            line = b''
                        else:
                            line += bytes([byte])
            except BlockingIOError:
                pass
        if switch and switch.search(data):
            set_speed(fd, args.port, int(args.switch[1]))
            switch = None
        if not sent and (after is None or after.search(data)):
            text = args.send.encode().decode('unicode_escape').encode('latin-1')
            if args.pace:
                for byte in text:
                    os.write(fd, bytes([byte]))
                    time.sleep(args.pace)
            else:
                os.write(fd, text)
            sent = True
        if until and until.search(data):
            break
    os.close(fd)
    if out:
        out.close()
    if stamps:
        stamps.close()
    sys.stdout.write(data.decode('latin-1').replace('\r', ''))
    if until and not until.search(data):
        sys.exit(1)


if __name__ == '__main__':
    main()
