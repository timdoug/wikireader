#!/usr/bin/env python3
"""Tests of the keyboard firmware in bench. usage: test.py BENCH IMAGE.bin [NAME]"""
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

BENCH, IMAGE = sys.argv[1:3]
FN, ESC, SHIFT, CTRL, RCTRL, INS, KANA = 0, 0x16, 5, 9, 0x4f, 0x1d, 0x4d
UP, LEFT, DOWN, RIGHT, ENTER, BKSP = 0x7b, 0x7c, 0x7e, 0x7f, 0x6c, 0x6d
F1, F2, F3, F4, PAUSE = 1, 0x31, 0x3d, 0x3e, 0x0a
# The matrix, line by line: USB HID usages, -1 where a key is absent.
KEYS = [-1, 0x3a, -1, -1, -1, 0xe1, -1, -1,  0x3e, 0xe0, 0x48, -1, -1, -1, -1, -1,
        0x1e, 0x35, 0x14, 4, 0x1d, 0x2b, 0x29, -1,  0x43, -1, -1, -1, -1, 0x49, -1, -1,
        0x46, -1, -1, 0x19, -1, -1, 0x44, -1,  0x1f, -1, 0x1a, 0x16, 0x1b, 0x39, 0x47, -1,
        -1, 0x3b, -1, -1, -1, -1, -1, 0x4d,  0x20, -1, 8, 7, 6, 0x3c, 0x3d, -1,
        -1, 0x4c, -1, -1, 0x45, -1, 0x2c, -1,  0x26, 0x41, 0x12, 0x0f, 0x37, 0x40, -1, 0xe4,
        0x24, 0x23, 0x18, 0x0d, 0x10, 0x1c, 0x0b, 0x11,  0x21, 0x22, 0x15, 9, 0x19, 0x17, 0x0a, 5,
        0x25, 0x2e, 0x0c, 0x0e, 0x36, 0x30, 0x3f, -1,  -1, 0x42, -1, -1, 0x28, 0x2a, -1, -1,
        0x27, 0x2d, 0x13, 0x33, 0x31, 0x2f, 0x34, 0x38,  -1, -1, -1, 0x52, 0x50, -1, 0x51, 0x4f]
HERE = (F1, F2, F3, F4)                 # not for the guest
PLAIN = [k for k, c in enumerate(KEYS) if c >= 0 and k not in HERE]
VERSION, VOLTAGE, CHARGE, SWITCHES, BREAK = 2, 3, 4, 5, 8
A, Q, S, W = 4, 0x14, 0x16, 0x1a


class Run:
    """One scenario: .keys [(ms, usage, state)], .messages, .states, .touches, .pages, .log"""
    def __init__(self, lines, hello=True, contention=0):
        lines = (['50 hello'] if hello else []) + lines
        lines.sort(key=lambda l: float(l.split()[0]))
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
            f.write('\n'.join(lines) + '\n')
        r = subprocess.run([BENCH, IMAGE, f.name], capture_output=True, text=True, timeout=200)
        os.unlink(f.name)
        self.log = r.stdout
        assert r.returncode == 0, r.stderr
        self.pages, self.keys, self.osd, self.pins = [], [], [], []
        self.messages, self.states, self.touches, self.serial, self.usb = [], [], [], [], []
        page = None
        for l in self.log.split('\n'):
            if re.match(r'\s+\|', l):
                page[1].append(l.strip()[1:-1])
                continue
            m = re.match(r'\s*([\d.]+)  (.*)', l)
            if not m:
                continue
            t, v = float(m[1]), m[2]
            w = v.split()
            if w[0] == 'KEY':
                self.keys.append((t, int(w[1], 16), int(w[2])))
            elif w[0] == 'MSG':
                self.messages.append((t, int(w[1]), int(w[2], 16), int(w[3], 16)))
            elif w[0] == 'STATE':
                self.states.append((t, *map(int, w[1:])))
            elif w[0] == 'TOUCH':
                self.touches.append(tuple(map(int, w[1:])))
            elif w[0] == 'SERIAL':
                self.serial += [int(x, 16) for x in w[1:]]
            elif w[0] == 'USB:':
                self.usb.append(v[5:])
            elif v.startswith('OSD screen'):
                assert v.endswith('ok'), l
                page = (t, [])
                self.pages.append(page)
            elif v.startswith('OSD cmd'):
                self.osd.append((t, v[8:]))
            elif re.match(r'P\d\.\d=', v):
                self.pins.append((t, v))
            assert not any(x in v for x in ('overwritten', 'WATCHDOG', 'USB overrun', 'bad xdata')), l
        # Erasing data flash stops the controller for 5 ms.
        assert 'timer 0 overrun' not in self.log or 'EEPROM erase' in self.log
        m = re.search(r'Interrupts up to ([\d.]+) us; stack up to (\w+); both ends drive the data line for ([\d.]+)', self.log)
        # The FPGA starts a new exchange after 95 us without a clock edge.
        assert float(m[1]) < 30 and int(m[2], 16) < 0xc0 and float(m[3]) <= contention, m[0]

    def reports(self, kind):
        """The messages of a kind that the last driver to start has received."""
        start = max([t for t, k, _, _ in self.messages if k == VERSION], default=0)
        return [(t, a, b) for t, k, a, b in self.messages if k == kind and t >= start]

    def makes(self):
        return [c for _, c, d in self.keys if d]

    def events(self):
        return [(c, bool(d)) for _, c, d in self.keys if d != 2]

    def held(self):
        h = set()
        for _, c, d in self.keys:
            if d == 1:
                assert c not in h, f'{c:x} pressed twice'
                h.add(c)
            elif d == 2:
                assert c in h, f'repeat of {c:x} without a press'
            else:
                assert c in h, f'release of {c:x} without a press'
                h.discard(c)
        return h


def tap(t, k, ms=60):
    return [f'{t} tap {k:x} {ms}']


def fn(t, k, ms=60):
    return [f'{t} down 0', f'{t+40} tap {k:x} {ms}', f'{t+60+ms} up 0']


def same(a, b):
    assert a == b, f'\n   got      {a}\n   expected {b}'


def every_key():
    L, want = [], []
    for i, k in enumerate(k for k in range(1, 128) if k not in HERE):
        L += tap(300 + 90 * i, k, 40)
        if KEYS[k] >= 0:
            want += [(KEYS[k], True), (KEYS[k], False)]
    r = Run(L + ['11700 end'])
    same(r.events(), want)
    same([s[1:] for s in r.states], [(0, 0, 120, 104)])


def fn_keys():
    L, want = [], []
    for i, (k, c) in enumerate([(LEFT, 0x4a), (RIGHT, 0x4d), (UP, 0x4b), (DOWN, 0x4e), (0x44, 0x45), (0x13, None), (0x12, None)]):
        L += fn(300 + 200 * i, k)
        want += [(c, True), (c, False)] if c else []
    # Fn released first, and Fn pressed while a key is held
    L += ['2000 down 0', f'2040 down {UP:x}', '2100 up 0', f'2200 up {UP:x}', f'2300 down {UP:x}', '2340 down 0', f'2400 up {UP:x}', '2440 up 0']
    want += [(0x4b, True), (0x4b, False), (0x52, True), (0x52, False)]
    r = Run(L + ['2600 end'])
    same(r.events(), want)
    r = Run(fn(300, 0x10) + fn(600, 0x38) + fn(900, 0x5a) + fn(2200, 0x10) + ['2600 end'])
    same([v for _, v in r.pins if v[:4] in ('P5.2', 'P3.4', 'P5.4')][2:], ['P5.2=1', 'P3.4=1', 'P5.4=0', 'P5.4=1', 'P5.2=0'])
    t = [t for t, v in r.pins if v[:4] == 'P5.4']
    assert 990 < t[1] - t[0] < 1010 and not r.keys
    same([a for _, a, _ in r.reports(SWITCHES)], [0, 4, 5, 1])


def repeats():
    for hold, k, c in ((None, 0x13, A), (SHIFT, 0x13, A), (SHIFT, 0x63, 0x0e), (CTRL, 0x3c, 6)):
        r = Run(([f'300 down {hold:x}'] if hold else []) + [f'350 down {k:x}', f'1500 up {k:x}'] + ([f'1600 up {hold:x}'] if hold else []) + ['1900 end'])
        t = [t for t, v, d in r.keys if d and v == c]
        assert len(t) in (13, 14) and 455 < t[1] - t[0] < 470 and all(55 < b - a < 62 for a, b in zip(t[1:], t[2:])), t
        assert not r.held() and r.makes().count(KEYS[hold] if hold else None) == (1 if hold else 0)
    # The newest key repeats, modifiers never do, Fn+Up repeats Page Up
    r = Run(['300 down 13', '400 down 2b', '1200 up 2b', '1800 up 13', '2000 down 5', '3000 up 5', '3100 down 0', f'3140 down {UP:x}', '4000 up 0', f'4050 up {UP:x}', '4300 end'])
    m = r.makes()
    assert m.count(A) == 1 and m.count(S) > 5 and m.count(0xe1) == 1 and m.count(0x4b) > 5 and 0x52 not in m and not r.held(), m



def phantom_keys():
    # A = line 2 row 3, W = line 5 row 2, S = line 5 row 3; the fourth corner is Q.
    r = Run(['300 down 13', '400 down 2b', '500 down 2a', '700 up 13', '800 up 2b', '900 up 2a', '1100 end'])
    same([c for c in r.makes()][:3], [A, S, W])
    assert Q not in r.makes() and not r.held()
    t = [t for t, c, d in r.keys if c == W and d]
    assert t[0] > 700, 'W was ambiguous until A was released'


def bounce():
    L = []
    for i in range(10):
        t = 300 + 200 * i
        L += [f'{t} down 13', f'{t+1} up 13', f'{t+2} down 13', f'{t+3.5} up 13', f'{t+5} down 13',
              f'{t+80} up 13', f'{t+81} down 13', f'{t+82} up 13', f'{t+84} down 13', f'{t+85} up 13']
    r = Run(L + ['2500 end'])
    same(r.events(), [(A, True), (A, False)] * 10)


def low_battery():
    L = ['0 chg 0', '0 batt 3150']
    L += [l for i in range(60) for l in tap(4800 + 137 * i, 0x13)]
    r = Run(L + ['13500 chg 1', '16000 end'])
    same(r.events(), [(A, True), (A, False)] * 60)
    assert r.pages and all('Low battery' in p[2] and 'charger' in p[3] for _, p in r.pages), r.pages
    a, b = r.pages[0][0], r.pages[-1][0]
    assert 4000 < a < 6500 and b - a < 5300, (a, b)
    same([v for _, v in r.osd], ['F0', 'A3', '93'])
    # charging started while the message was up: it goes at once
    r = Run(['0 chg 0', '0 batt 3150', '6500 chg 1', '9000 end'])
    assert r.pages and r.pages[-1][0] < 7200
    same([v for _, v in r.osd], ['F0', 'A3', '93'])
    # not low: 3.35 V, and 3.1 V while charging
    assert not Run(['0 chg 0', '0 batt 3350', '9000 end']).pages
    assert not Run(['0 batt 3100', '9000 end']).pages


def status_page():
    r = Run(['0 batt 3712', '0 chg 0', f'280 down 13'] + fn(300, 8) + ['700 up 13'] + tap(900, 0x12) + fn(2500, 0x38) + fn(2700, 0x10)
            + tap(4500, ESC) + tap(4800, 0x12) + ['5200 end'])
    same(r.events(), [(A, True), (A, False), (Q, True), (Q, False)])
    p = [x for _, x in r.pages]
    assert re.match(r'Battery  :  2\d% 37\d\d mV', p[0][0]) and 'Not charging' in p[0][1] and 'OFF' in p[0][3] and 'LCD' in p[0][2], p[0]
    assert 'ON ' in p[-1][3] and 'VGA  ' in p[-1][2] and 'Linked' in p[-1][4], p[-1]
    assert r.pages[0][0] < 700, 'the page opens at once'
    same([v for _, v in r.osd], ['F0', 'A3', '93'])
    same([v for _, v in r.pins if v.startswith('P5.1')], ['P5.1=0', 'P5.1=1'])
    r = Run(fn(300, 8) + fn(2000, 8) + tap(2600, 0x12) + ['3000 end'])        # the same keys close it
    same(r.events(), [(Q, True), (Q, False)])


def monitor_menu():
    L = fn(300, 0x3e)
    for i, k in enumerate((UP, DOWN, LEFT, RIGHT, ENTER, BKSP, 0x13)):
        L += tap(600 + 150 * i, k)
    r = Run(L + tap(1800, ESC) + tap(2000, 0x13) + ['2300 end'])
    same([v for _, v in r.osd if v[0] == 'A'], ['A0', 'A2', 'A1', 'A1', 'A2', 'A0', 'A4', 'A3'])
    same([v for _, v in r.osd if v[0] == '9'], ['90', '92', '91', '91', '92', '90', '94', '93'])
    same(r.events(), [(A, True), (A, False)])
    r = Run(fn(300, 0x3e) + tap(31500, 0x13) + ['32000 end'])                 # closes alone after 30 s
    same([v for _, v in r.osd if v[0] == 'A'], ['A0', 'A3'])
    same(r.events(), [(A, True), (A, False)])
    r = Run(fn(300, 8) + fn(1000, 0x3e) + fn(1400, 0x3d) + ['3000 end'])      # from page to page
    same([v for _, v in r.osd if v[0] == 'A'], ['A3', 'A0', 'A3'])
    assert 'Key mapping' in r.pages[-1][1][0]


def mapping():
    names = ['Ctrl', 'F7', 'HOME', 'F6', 'F8', 'Alt']
    codes = [0xe4, 0x40, 0x4a, 0x3f, 0x41, 0xe2]
    for k, row, address, default in ((RCTRL, 2, 0x100, 0), (INS, 3, 0x300, 0), (KANA, 4, 0x400, 1)):
        n, c = list(names), list(codes)
        if k != RCTRL:
            n[0], c[0] = 'INS', 0x49
        r = Run(fn(300, 0x3d) + [l for i in range(6) for l in fn(1500 + 1200 * i, k)] + ['9000 end'])
        seen = []
        for _, p in r.pages:
            v = p[row][10:18].strip()
            if not seen or seen[-1] != v:
                seen.append(v)
        same(seen, [n[(default + i) % 6] for i in range(7)])
        same(re.findall(r'EEPROM\[(\w+)\]=(\w+)', r.log), [(f'{address:04X}', f'{(default + 1 + i) % 6 + 1:02X}') for i in range(6)])
        for v in range(8):
            r = Run([f'0 ee {address:x} {v}'] + tap(300, k) + ['600 end'])
            want = c[v - 1] if 1 <= v <= 6 else c[default]
            same(r.events(), [(want, True), (want, False)])


def battery():
    last = -1
    for mv in range(2900, 4301, 100):
        for vcc in ((3300, 3200) if mv == 3700 else (3300,)):
            r = Run([f'0 batt {mv}', f'0 vcc {vcc}', '0 chg 0', '700 end'])
            _, lo, hi = r.reports(VOLTAGE)[-1]
            _, pc, chg = r.reports(CHARGE)[-1]
            assert abs((hi << 8 | lo) - mv) <= 15 and chg == 0, (mv, vcc, hi << 8 | lo)
            if vcc == 3300:
                assert pc >= last
                last = pc
            assert (mv > 3200 or pc == 0) and (mv < 4200 or pc == 100)
    # A change of the charge line is sent in about two seconds, else every ten.
    r = Run(['0 chg 0', '0 batt 3800', '6000 chg 1', '20000 end'])
    t = [t for t, _, _ in r.reports(CHARGE)]
    same([c for _, _, c in r.reports(CHARGE)], [0, 1, 1])
    assert 6000 < t[1] < 6800 and 9800 < t[2] - t[1] < 10800, t
    # A driver that starts later gets the state at once.
    r = Run(['3000 hello', '3100 end'], hello=False)
    (start, *version), = r.reports(VERSION)
    same([m[1] for m in r.messages if m[0] >= start], [VERSION, SWITCHES, VOLTAGE, CHARGE])
    assert r.messages[-1][0] < 3300 and version == [2, 0]


def usb_serial():
    r = Run(['0 batt 3712', '0 chg 1', '1500 ser 3f', '2000 end'])
    m = re.match(r'keyboard [\d.]+: battery (\d+) mV, (\d+)%, charging, FPGA linked', r.usb[0])
    assert m and abs(int(m[1]) - 3712) < 15, r.usb
    # 7F at 2400 baud arrives as two breaks.
    sync = [f'{1000 + 30 * i + 3.3 * j:.1f} brk' for i in range(9) for j in (0, 1)]
    assert 'boot ROM' not in Run(sync + ['1290 ser 41', '1300 brk', '1303.3 brk', '2000 end']).log
    assert 'boot ROM' not in Run(sync + ['1500 brk', '1503.3 brk', '2000 end']).log
    assert 'boot ROM' in Run(sync + ['1300 brk', '1303.3 brk', '2000 end'], hello=False).log
    # The console: both directions at full speed, with keys in between.
    text = 'The quick brown fox jumps over the lazy dog. ' * 9
    L = ['200 send 2 3 1', f'300 type {text}', f'300 print {text}_'] + [l for i in range(8) for l in tap(300 + 50 * i, 0x50 + i, 30)]
    r = Run(L + ['600 brk', '601 type h', '900 end'])
    same(bytes(r.serial).decode(), text + 'h')
    # The emulator ends a line of output after 190 characters.
    same(''.join(r.usb), text)
    same(len(r.reports(BREAK)), 1)
    same(len(r.events()), 16)
    assert not r.held()


def pointer():
    def rest(r):
        return [x[1:] for x in r.states]
    r = Run(tap(300, F1) + tap(500, F2) + tap(700, F3) + ['900 down 1', f'950 down {F3:x}', '1000 up 1', f'1100 up {F3:x}', '1300 end'])
    same([x[0] for x in rest(r)], [0, 2, 0, 4, 0, 1, 0, 2, 3, 1, 0])
    assert not r.keys and not r.touches
    # Moves of four dots, then eight at each repeat, up to the edge.
    r = Run(tap(300, F4) + tap(500, RIGHT) + tap(700, UP) + [f'900 down {LEFT:x}', f'2600 up {LEFT:x}'] + tap(2700, 0x13) + ['2900 end'])
    x = [s[3] for s in r.states]
    same(x[:7], [120, 120, 124, 124, 120, 112, 104])
    same((x[-1], r.states[-1][4]), (0, 100))
    same(r.events(), [(A, True), (A, False)])
    assert not r.touches
    r = Run(tap(300, F4) + [f'500 down {RIGHT:x}', f'2300 up {RIGHT:x}', f'2400 down {DOWN:x}', f'4200 up {DOWN:x}', '4300 end'])
    same(r.states[-1][1:], (0, 1, 239, 207))
    # A touch with a drag, and a touch for as short as a key can be pressed.
    r = Run(tap(300, F4) + [f'500 down {ENTER:x}'] + tap(600, LEFT) + tap(700, DOWN) + [f'800 up {ENTER:x}'] + tap(900, ENTER, 9) + tap(1100, ESC) + tap(1300, ESC) + tap(1500, ENTER) + ['1700 end'])
    same(r.touches, [(1, 120, 104), (1, 116, 104), (1, 116, 108), (0, 116, 108), (1, 116, 108), (0, 116, 108)])
    same(r.events(), [(0x29, True), (0x29, False), (0x28, True), (0x28, False)])
    same(r.states[-1][2], 0)
    # F4 during a touch ends it. A key stays with the side that took the press.
    r = Run(tap(300, F4) + [f'500 down {ENTER:x}'] + tap(600, F4) + [f'800 up {ENTER:x}', f'900 down {UP:x}'] + tap(1000, F4) + [f'1200 up {UP:x}', '1300 end'])
    same(r.touches, [(1, 120, 104), (0, 120, 104)])
    same(r.events(), [(0x52, True), (0x52, False)])
    same(r.states[-1][1:], (0, 1, 120, 104))


def guest_messages():
    r = Run(['300 send 2 0 1', '400 send 2 1 1', '500 send 2 2 1', '600 send 2 0 0', '700 send 2 1 0', '800 send 2 2 0', '1000 end'])
    same([v for _, v in r.pins][2:], ['P3.4=1', 'P5.0=0', 'P5.2=1', 'P3.4=0', 'P5.0=1', 'P5.2=0'])
    same([a for _, a, _ in r.reports(SWITCHES)], [0, 1, 3, 7, 6, 4, 0])
    # Text on the display: it waits for a page to close, and ends by itself.
    text = 'Hello from Linux'
    L = ['300 send 4 0'] + [f'300 send 3 {64 + 8 + i:x} {ord(c):x}' for i, c in enumerate(text)] + ['310 send 4 2']
    r = Run(L + tap(500, 0x13) + ['4000 end'])
    assert r.pages and all(p[2].strip() == text and not ''.join(p[:2] + p[3:]).strip() for _, p in r.pages), r.pages
    same([v for _, v in r.osd], ['F0', 'A3', '93'])
    assert 2200 < r.osd[0][0] < 2700
    same(r.events(), [(A, True), (A, False)])
    r = Run(L + fn(600, 8) + tap(1500, ESC) + ['4000 end'])
    assert 'Battery' in r.pages[1][1][0] and r.pages[-1][1][2].strip() == text
    r = Run(L + ['900 send 4 0', '3000 end'])
    assert r.pages[-1][0] < 1200 and [v for _, v in r.osd] == ['F0', 'A3', '93']


def guest_stalls():
    # Keys wait for a guest that stops reading. Buttons don't.
    L = ['200 stall 1'] + [l for i in range(8) for l in tap(300 + 50 * i, 0x50 + i, 30)] + tap(800, F1) + tap(950, F4) + tap(1100, LEFT)
    r = Run(L + ['1400 stall 0', '1600 end'])
    same(r.events(), [(KEYS[0x50 + i], d) for i in range(8) for d in (True, False)])
    assert r.keys[0][0] >= 1400
    same([s[1:] for s in r.states[1:]], [(2, 0, 120, 104), (0, 0, 120, 104), (0, 1, 120, 104), (0, 1, 116, 104)])
    # More keys than the queue has room for: each press that arrives has a release.
    L = ['200 stall 1'] + [l for i in range(40) for l in tap(300 + 50 * i, 0x50 + i % 8, 30)]
    r = Run(L + tap(2400, F2) + ['2600 stall 0', '3000 end'])
    assert len(r.events()) >= 31 and not r.held()
    same([s[1] for s in r.states], [0, 4, 0])
    # A new driver doesn't get old keys: it starts at the version.
    r = Run(L + [f'290 down {ENTER:x}', '2400 hello', '2410 stall 0', f'2500 up {ENTER:x}'] + tap(2600, 0x13) + ['2900 end'])
    start = r.reports(VERSION)[0][0]
    assert start > 2400
    same([(c, bool(d)) for t, c, d in r.keys if t > start], [(A, True), (A, False)])


def fpga_reset():
    # Fn+R, or a new configuration: the link starts again, without old keys.
    L = ['300 down 13', '400 fpga 0'] + tap(500, 0x2b) + tap(600, F2) + ['800 up 13', '1000 fpga 1', '1020 hello']
    r = Run(L + tap(1200, 0x12) + tap(1400, F1) + ['1600 end'])
    same([(c, d) for t, c, d in r.keys if t > 1000], [(Q, 1), (Q, 0)])
    same([s[1] for s in r.states if s[0] > 1000], [2, 0])
    same(len([m for m in r.messages if m[1] == VERSION]), 4)
    # Without an FPGA the pages work.
    r = Run(['10 fpga 0'] + tap(300, F4) + [l for i in range(20) for l in tap(400 + 50 * i, 0x13, 20)] + fn(1500, 8) + tap(2500, ESC) + ['3000 end'], hello=False)
    assert 'No answer' in r.pages[0][1][4] and [v for _, v in r.osd] == ['F0', 'A3', '93'], r.log


def noisy_link():
    # Wrong bits on both wires: every frame has a CRC and is sent again.
    L = ['200 send 2 3 1', '250 noise 400'] + tap(300, F4)
    want, text = [], 'All work and no play makes Jack a dull boy. ' * 4
    for i in range(30):
        L += tap(400 + 50 * i, 0x50 + i % 8, 30)
        want += [(KEYS[0x50 + i % 8], True), (KEYS[0x50 + i % 8], False)]
    L += [f'500 type {text}', f'500 print {text}_'] + tap(1000, ENTER, 200) + ['2200 noise 0', '2500 end']
    r = Run(L, contention=100)
    same(r.events(), want)
    same(bytes(r.serial).decode(), text)
    same(''.join(r.usb), text)
    same(r.touches, [(1, 120, 104), (0, 120, 104)])
    # A wire without contact for a while: the keys arrive later.
    L = tap(300, 0x13) + ['345 cut 1'] + tap(385, 0x2b, 20) + ['420 cut 0'] + tap(600, 0x12)
    r = Run(L + ['900 end'])
    same(r.events(), [(c, d) for c in (A, S, Q) for d in (True, False)])


def random_typing():
    r, t, held, L, want = random.Random(7), 300.0, [], [], {}
    for _ in range(600):
        # Two keys at most, next to Shift: enough to overlap, never a rectangle.
        if held and (len(held) == 2 or r.random() < .5):
            k = held.pop(r.randrange(len(held)))
            L.append(f'{t:.1f} up {k:x}')
        else:
            k = r.choice([k for k in PLAIN if k not in held])
            held.append(k)
            L.append(f'{t:.1f} down {k:x}')
            want[KEYS[k]] = want.get(KEYS[k], 0) + 1
        t += r.choice((20, 27, 35, 60))
    L += [f'{t:.1f} up {k:x}' for k in held]
    x = Run(L + [f'{t + 300:.1f} end'])
    got = {}
    for c, d in x.events():
        if not d:
            continue
        got[c] = got.get(c, 0) + 1
    same({c: n for c, _, n in sorted((c, 0, n) for c, n in got.items())}, dict(sorted(want.items())))
    assert not x.held()


TESTS = [every_key, fn_keys, repeats, phantom_keys, bounce, low_battery, status_page, monitor_menu, mapping, battery,
         usb_serial, pointer, guest_messages, guest_stalls, fpga_reset, noisy_link, random_typing]
chosen = [t for t in TESTS if len(sys.argv) < 4 or t.__name__ in sys.argv[3:]]


def attempt(t):
    try:
        t()
    except Exception as e:
        tb = e.__traceback__
        while tb.tb_next and tb.tb_next.tb_frame.f_code.co_name != 'same':
            tb = tb.tb_next
        return f'{type(e).__name__} in {tb.tb_frame.f_code.co_name}, line {tb.tb_lineno}: {str(e)[:600]}'


failed = 0
with ThreadPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
    for t, error in zip(chosen, pool.map(attempt, chosen)):
        print(f'{"FAIL" if error else "ok  "} {t.__name__}' + (f'\n     {error}' if error else ''))
        failed += error is not None
print(f'{len(chosen) - failed} of {len(chosen)} tests passed')
sys.exit(failed != 0)
