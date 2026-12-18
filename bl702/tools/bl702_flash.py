#!/usr/bin/env python3
"""Flash the BL702 on the Tang Primer 20K Dock with open tools only.

  rom-info  PORT                      read-only: ROM version, secure boot, chip ID
  load      PORT FLASHER.bin          load the open RAM flasher through the ROM;
                                      prints the port it comes back on
  info      FPORT                     flasher: flash size, JEDEC ID, chip ID
  backup    FPORT OUT.bin             flasher: read the whole flash, check SHA-256
  write     FPORT IMAGE.bin           flasher: erase, write at 0x0, check SHA-256
  reset     FPORT                     flasher: reset the chip
  dump      FPORT OUT.bin             flasher: read memory twice (default: the
            [--addr A] [--length N]   128 KB mask ROM at 0x21000000)

PORT is the mask ROM loader (702-BOOT held at power-on, VID:PID ffff:ffff).
FPORT is the flasher, which enumerates after `load` as a new CDC-ACM port.

ROM protocol: blisp lib/blisp.c and the MIT bflb-mcu-tool
(libs/bflb_img_loader.py, libs/bl702/chiptype_patch.py). Flasher protocol:
bl702/flasher/src/isp.h.
"""
import argparse
import glob
import hashlib
import os
import select
import struct
import sys
import termios
import time
import tty
import zlib

# RAM-load boot header: the header blisp sends before its loader
# (blisp_easy_load_ram_app), with the FCFG magic cleared; byte-identical to
# the header of eflash_loader_32m.bin from bflb-mcu-tool 1.10.0.
RAM_BOOT_HEADER = bytes.fromhex(
    '42464e500100000000000000040101016699ff039f009f0004ef0001c72052d8'
    '060232000b010b013b01bb006b01eb02eb02025000010001010002010101ab01'
    '053500000131000038ff20ff77030240770302f02c01b004b0040500400d0300'
    '48d7bdc4000000000404000102000000bb144e82000303000100000000000000'
    '00000122efbeadde000000000000000000000000000000000000000000000000'
    '000000000000000000000000efbeadde')
RAM_ENTRY = 0x22010000
SEG_CHUNK = 4092                      # blisp_easy_load_segment_data
FLASH_CHUNK = 4096                    # ISP_MAX_DATA in the flasher


class Port:
    def __init__(self, path):
        self.path = path
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[4] = attrs[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        termios.tcflush(self.fd, termios.TCIOFLUSH)

    def write(self, data):
        view = memoryview(data)
        while view:
            _, ready, _ = select.select([], [self.fd], [], 5)
            if not ready:
                raise SystemExit(f'{self.path}: write timed out')
            try:
                n = os.write(self.fd, view)
            except BlockingIOError:
                continue
            view = view[n:]

    def read(self, n, timeout):
        data = b''
        deadline = time.monotonic() + timeout
        while len(data) < n and time.monotonic() < deadline:
            ready, _, _ = select.select([self.fd], [], [], 0.02)
            if ready:
                try:
                    data += os.read(self.fd, n - len(data))
                except BlockingIOError:
                    pass
        return data

    def close(self):
        os.close(self.fd)

    def command(self, cmd, payload=b'', checksum=True, data=False, timeout=2.0):
        n = len(payload)
        csum = (n + (n >> 8) + sum(payload)) & 0xff if checksum else 0
        self.write(bytes([cmd, csum, n & 0xff, n >> 8]) + payload)
        status = self.read(2, timeout)
        while status == b'PD':                       # pending: long erase
            status = self.read(2, timeout)
        if status == b'FL':
            err = int.from_bytes(self.read(2, 0.5), 'little')
            raise SystemExit(f'command 0x{cmd:02x} failed: error 0x{err:04x}')
        if status != b'OK':
            raise SystemExit(f'command 0x{cmd:02x}: unexpected reply {status!r}')
        if not data:
            return b''
        length = int.from_bytes(self.read(2, 0.5), 'little')
        reply = self.read(length, max(0.5, timeout))
        if len(reply) != length:
            raise SystemExit(f'command 0x{cmd:02x}: {len(reply)} of {length} bytes')
        return reply


# ---- mask ROM ----

def read_until_idle(port, idle=0.1, limit=1.0):
    data, end = b'', time.monotonic() + limit
    while time.monotonic() < end:
        chunk = port.read(4096, idle)
        if not chunk:
            break
        data += chunk
    return data


def rom_handshake(port):
    """The USB handshake of Bouffalo Dev Cube (bflb_interface_uart.py
    if_shakehand): reset string, 50 ms, drain, 600 'U' in one write, read
    until idle, 30 ms, drain. The ROM returns OK, then parses the 'U' bytes
    left after the handshake as a command frame with length 0x5555 and
    returns FL 0x0102. On a BL702 a short run (128 'U', or 16 at a time up
    to the OK) left fewer than four, which completed a bad header with the
    first byte of the next command and turned the reply to get_boot_info
    into FL 0x0102. With 600 the error arrives here and the parser is clean
    afterwards. The reply to a reset string sent to a ROM already past the
    handshake does not contain OK, so only a silent ROM (still enumerating)
    gets a retry."""
    for _ in range(3):
        port.write(b'BOUFFALOLAB5555RESET\0\0')
        time.sleep(0.05)
        read_until_idle(port)
        port.write(b'U' * 600)
        ack = read_until_idle(port)
        if b'OK' in ack:
            time.sleep(0.03)
            read_until_idle(port)
            return
        if ack:
            raise SystemExit(f'boot ROM returned {ack.hex(" ")} without OK; '
                             'hold 702-BOOT and replug, then retry')
    raise SystemExit('no OK from the boot ROM; is the board in 702-BOOT mode?')


def rom_boot_info(port):
    info = port.command(0x10, checksum=False, data=True)
    if info[0:4] == b'\xff\xff\xff\xff':
        raise SystemExit('this port answers as a loader, not the mask ROM')
    return info


def describe_rom(info):
    print('ROM version  ', '.'.join(str(b) for b in info[0:4]))
    print('sign (eFuse) ', info[4])
    print('encrypt      ', info[5])
    print('chip ID      ', info[16:24].hex())


def secure_boot_off(info):
    return info[4] == 0 and info[5] == 0


def ram_image(flasher_bin):
    """Code and data of an SDK RAM build (bl702_ram.ld): after the
    176-byte boot header and the 16-byte segment header."""
    data = open(flasher_bin, 'rb').read()
    if data[0:4] != b'BFNP' or struct.unpack_from('<I', data, 176)[0] != RAM_ENTRY:
        raise SystemExit(f'{flasher_bin}: not an SDK RAM build at 0x{RAM_ENTRY:08x}')
    payload = data[192:]
    return payload + bytes(-len(payload) % 16)   # the vendor tool pads to 16


def segment_header(payload):
    head = struct.pack('<III', RAM_ENTRY, len(payload), zlib.crc32(payload))
    return head + struct.pack('<I', zlib.crc32(head))


def ports_now(pattern):
    return set(glob.glob(pattern))


def load(rom_path, flasher_bin, port_glob, wait):
    payload = ram_image(flasher_bin)
    before = ports_now(port_glob)
    port = Port(rom_path)
    try:
        rom_handshake(port)
        info = rom_boot_info(port)
        describe_rom(info)
        if not secure_boot_off(info):
            raise SystemExit('secure boot is on; not loading')
        port.command(0x11, RAM_BOOT_HEADER, checksum=False)
        # The ROM answers with the segment header as it decoded it
        echo = port.command(0x17, segment_header(payload), checksum=False, data=True)
        if echo[0:8] != segment_header(payload)[0:8]:
            raise SystemExit(f'ROM decoded the segment header as {echo.hex()}')
        for off in range(0, len(payload), SEG_CHUNK):
            port.command(0x18, payload[off:off + SEG_CHUNK], checksum=False)
        port.command(0x19, checksum=False)                       # check_image
        # BL702 run_image: HBN magic + entry, then a CPU reset (vendor
        # chiptype_patch.img_load_create_predata_before_run_img)
        writes = [(0x4000F100, 0x4E424845), (0x4000F104, RAM_ENTRY),
                  (0x40000018, 0), (0x40000018, 2)]
        port.write(b''.join(bytes([0x50, 0, 8, 0]) + struct.pack('<II', a, v)
                            for a, v in writes))
        try:
            port.read(8, 0.3)
        except OSError:          # the flasher detaches USB: the ROM port is gone
            pass
    finally:
        port.close()
    deadline = time.monotonic() + wait
    while time.monotonic() < deadline:
        new = sorted(ports_now(port_glob) - before - {rom_path})
        if new:
            return new[0]
        time.sleep(0.1)
    raise SystemExit(f'the flasher did not appear as {port_glob} within {wait} s')


# ---- open flasher ----

def flasher_info(port):
    info = port.command(0x10, data=True)
    if info[0:4] != b'\xff\xff\xff\xff':
        raise SystemExit('this port is not the flasher')
    size, jedec = struct.unpack_from('<II', info, 8)
    return size, jedec, info[16:24]


def flash_sha256(port, addr, length):
    return port.command(0x3d, struct.pack('<II', addr, length), data=True, timeout=30)


def backup(port, out):
    size, jedec, chip = flasher_info(port)
    if os.path.exists(out):
        raise SystemExit(f'{out} exists; not overwriting a backup')
    data = bytearray()
    for addr in range(0, size, FLASH_CHUNK):
        data += port.command(0x32, struct.pack('<II', addr, FLASH_CHUNK), data=True)
    if flash_sha256(port, 0, size) != hashlib.sha256(data).digest():
        raise SystemExit('backup read back differently from the flash hash')
    with open(out, 'xb') as f:
        f.write(data)
    print(f'{out}: {size} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}')


def dump(port, addr, length, out):
    """Read memory with word loads (flasher command 0x70), twice; the two
    reads must agree. The default range is the mask ROM. The low 92 KB of the
    ROM reads back as 0xdeadbeef: it is read-protected for every bus master
    (a copy by the ROM's own MemCpy returns the same), so only the driver
    library above 0x21017000 comes out."""
    flasher_info(port)
    if addr % 4 or length % 4:
        raise SystemExit('address and length must be multiples of 4')
    if os.path.exists(out):
        raise SystemExit(f'{out} exists; not overwriting it')
    reads = []
    for _ in range(2):
        data = bytearray()
        for a in range(addr, addr + length, FLASH_CHUNK):
            n = min(FLASH_CHUNK, addr + length - a)
            data += port.command(0x70, struct.pack('<II', a, n // 4), data=True)
        reads.append(bytes(data))
    if reads[0] != reads[1]:
        raise SystemExit('two reads of the range differ')
    with open(out, 'xb') as f:
        f.write(reads[0])
    print(f'{out}: {length} bytes from 0x{addr:08x}, SHA-256 {hashlib.sha256(reads[0]).hexdigest()}')


def check_flash_image(image):
    if image[0:4] != b'BFNP' or image[8:12] != b'FCFG':
        raise SystemExit('image does not start with a BL702 boot header')
    if image[0x60:0x64] != struct.pack('<I', zlib.crc32(image[0x0c:0x60])):
        raise SystemExit('flash config CRC is wrong; run bl702_header.py first')
    if image[0x70:0x74] != struct.pack('<I', zlib.crc32(image[0x68:0x70])):
        raise SystemExit('clock config CRC is wrong; run bl702_header.py first')
    off, n = struct.unpack_from('<I', image, 0x80)[0], struct.unpack_from('<I', image, 0x78)[0]
    if off + n != len(image):
        raise SystemExit(f'header says {off}+{n} bytes, file has {len(image)}')


def write(port, path):
    image = open(path, 'rb').read()
    check_flash_image(image)
    size, _, _ = flasher_info(port)
    if len(image) > size:
        raise SystemExit(f'image of {len(image)} bytes, flash of {size}')
    port.command(0x30, struct.pack('<II', 0, len(image)), timeout=30)
    for addr in range(0, len(image), FLASH_CHUNK):
        port.command(0x31, struct.pack('<I', addr) + image[addr:addr + FLASH_CHUNK])
    if flash_sha256(port, 0, len(image)) != hashlib.sha256(image).digest():
        raise SystemExit('flash contents differ from the image after writing')
    print(f'wrote {len(image)} bytes at 0x0, SHA-256 {hashlib.sha256(image).hexdigest()}')


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('rom-info'); s.add_argument('port')
    s = sub.add_parser('load'); s.add_argument('port'); s.add_argument('flasher')
    s.add_argument('--port-glob', default='/dev/cu.usbmodem*')
    s.add_argument('--wait', type=float, default=10)
    s = sub.add_parser('info'); s.add_argument('port')
    s = sub.add_parser('backup'); s.add_argument('port'); s.add_argument('out')
    s = sub.add_parser('write'); s.add_argument('port'); s.add_argument('image')
    s = sub.add_parser('reset'); s.add_argument('port')
    s = sub.add_parser('dump'); s.add_argument('port'); s.add_argument('out')
    s.add_argument('--addr', type=lambda v: int(v, 0), default=0x21000000)
    s.add_argument('--length', type=lambda v: int(v, 0), default=0x20000)
    a = p.parse_args()

    if a.cmd == 'load':
        print(load(a.port, a.flasher, a.port_glob, a.wait))
        return
    port = Port(a.port)
    try:
        if a.cmd == 'rom-info':
            rom_handshake(port)
            info = rom_boot_info(port)
            describe_rom(info)
            print('secure boot', 'off' if secure_boot_off(info) else 'ON')
        elif a.cmd == 'info':
            size, jedec, chip = flasher_info(port)
            print(f'flash {size} bytes, JEDEC ID 0x{jedec:06x}, chip ID {chip.hex()}')
        elif a.cmd == 'backup':
            backup(port, a.out)
        elif a.cmd == 'write':
            write(port, a.image)
        elif a.cmd == 'dump':
            dump(port, a.addr, a.length, a.out)
        elif a.cmd == 'reset':
            port.command(0x21)
    finally:
        port.close()


if __name__ == '__main__':
    main()
