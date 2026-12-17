#!/usr/bin/env python3
"""BL702 mask ROM loader model on a pseudo-terminal, for testing
bl702_flash.py without a board.

It accepts the exchanges described in blisp lib/blisp.c and the MIT
bflb-mcu-tool, and checks what the real ROM checks: the flash and clock
config CRCs of the boot header (when their magic words are present), the
segment header CRC, the segment data CRC at check_image, and that the
boot-to-RAM sequence (HBN magic, entry, CPU reset) points at the loaded
segment. At the reset it starts the flasher model (isp_host) on a new link,
which is how the board re-enumerates.

  rom_sim.py LINK FLASH_FILE FLASHER_BIN ISP_HOST FLASHER_LINK
"""
import os
import pty
import select
import struct
import subprocess
import sys
import tty
import zlib

link, flash_file, flasher_bin, isp_host, flasher_link = sys.argv[1:6]

master, slave = pty.openpty()
tty.setraw(slave)
name = os.ttyname(slave)
if os.path.lexists(link):
    os.unlink(link)
os.symlink(name, link)

buf = b''
boot_header = None
segment = None          # (dest, length, data crc)
seg_data = b''
hbn = {}


def log(*a):
    print('rom_sim:', *a, file=sys.stderr, flush=True)


def send(data):
    os.write(master, data)


def fail(code):
    send(b'FL' + struct.pack('<H', code))


def need(n):
    global buf
    while len(buf) < n:
        r, _, _ = select.select([master], [], [], 5)
        if not r:
            return False
        buf += os.read(master, 4096)
    return True


def take(n):
    global buf
    d, buf = buf[:n], buf[n:]
    return d


def check_boot_header(h):
    if h[0:4] != b'BFNP':
        return 'magic'
    if h[8:12] == b'FCFG' and h[0x60:0x64] != struct.pack('<I', zlib.crc32(h[0x0c:0x60])):
        return 'flash config CRC'
    if h[0x64:0x68] == b'PCFG' and h[0x70:0x74] != struct.pack('<I', zlib.crc32(h[0x68:0x70])):
        return 'clock config CRC'
    crc_ignore = h[0x76] & 1
    if not crc_ignore and h[0xac:0xb0] != struct.pack('<I', zlib.crc32(h[0:0xac])):
        return 'header CRC'
    if h[0x74] & 0x0f:
        return 'sign/encrypt requested'
    return None


def boot_ram():
    """CPU reset with the HBN boot-to-RAM magic set."""
    entry = hbn.get(0x4000F104)
    if hbn.get(0x4000F100) != 0x4E424845:
        log('reset without the HBN magic: boots from flash, not RAM')
        sys.exit(3)
    if segment is None or entry != segment[0]:
        log(f'entry 0x{entry:08x} is not the loaded segment')
        sys.exit(3)
    want = open(flasher_bin, 'rb').read()[192:]
    if seg_data[:len(want)] != want or any(seg_data[len(want):]):
        log('RAM contents differ from the flasher build')
        sys.exit(3)
    log(f'boot RAM image at 0x{entry:08x}, {len(seg_data)} bytes; re-enumerating')
    os.unlink(link)
    os.close(master)
    os.execv(isp_host, [isp_host, flash_file, flasher_link])


SYNC_NEEDED = 94
MAX_FRAME = 4096
sync_seen = 0
handshaken = False
while True:
    if not need(1):
        continue
    # Handshake: optional "BOUFFALOLAB5555RESET\0\0" then a run of 'U'
    # At a frame boundary the reset string re-arms the handshake (a second
    # rom-info on the Dock without a replug works).
    if buf.startswith(b'BOUFFALOLAB5555RESET'):
        if not need(22):
            continue
        take(22)
        handshaken, sync_seen = False, 0
        continue
    # The BL702 ROM returns OK partway through the 'U' run (after 93 to 95 of
    # them on the Dock) and parses the rest as command frames: a long rest
    # draws FL 0x0102 at once, and fewer than four combine with the first
    # bytes of the next command into a bad header.
    if buf[0:1] == b'U' and not handshaken:
        while need(1) and buf[0:1] == b'U' and sync_seen < SYNC_NEEDED:
            take(1)
            sync_seen += 1
        if sync_seen < SYNC_NEEDED:
            continue
        send(b'OK')
        handshaken = True
        continue
    if not handshaken:
        take(1)
        continue
    if not need(4):
        continue
    cmd, _, n = struct.unpack('<BBH', buf[:4])
    if n > MAX_FRAME:
        log(f'frame length 0x{n:04x}: FL 0x0102, input flushed')
        buf = b''
        while select.select([master], [], [], 0.02)[0]:
            os.read(master, 4096)
        fail(0x0102)
        continue
    if not need(4 + n):
        log('short command')
        sys.exit(4)
    take(4)
    p = take(n)
    if cmd == 0x10:
        info = bytes([1, 0, 2, 0]) + bytes(12) + bytes.fromhex('0211223344550000')
        send(b'OK' + struct.pack('<H', len(info)) + info)
    elif cmd == 0x11:
        err = check_boot_header(p) if n == 176 else 'length'
        if err:
            log('boot header rejected:', err)
            fail(0x0204)
        else:
            boot_header = p
            send(b'OK')
    elif cmd == 0x17:
        dest, length, dcrc, hcrc = struct.unpack('<IIII', p)
        if boot_header is None or hcrc != zlib.crc32(p[:12]):
            log('segment header rejected')
            fail(0x0205)
        else:
            segment = (dest, length, dcrc)
            seg_data = b''
            send(b'OK' + struct.pack('<H', 16) + p)
    elif cmd == 0x18:
        if segment is None or len(seg_data) + n > segment[1]:
            log('segment data overflow')
            fail(0x0206)
        else:
            seg_data += p
            send(b'OK')
    elif cmd == 0x19:
        if segment is None or len(seg_data) != segment[1] or zlib.crc32(seg_data) != segment[2]:
            log('check_image failed')
            fail(0x0207)
        else:
            send(b'OK')
    elif cmd == 0x50:
        addr, value = struct.unpack('<II', p)
        hbn[addr] = value
        if addr == 0x40000018 and value == 2:
            boot_ram()
        send(b'OK')
    else:
        log(f'unhandled command 0x{cmd:02x}')
        fail(0x0001)
