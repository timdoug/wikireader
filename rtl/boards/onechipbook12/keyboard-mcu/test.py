#!/usr/bin/env python3
"""Tests of the keyboard firmware in emu. usage: test.py EMU IMAGE.bin [NAME]"""
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

EMU, IMAGE = sys.argv[1:3]
E = 0x100       # E0 prefix
FN, ESC, SHIFT, CTRL, RCTRL, INS, KANA = 0, 0x16, 5, 9, 0x4f, 0x1d, 0x4d
UP, LEFT, DOWN, RIGHT, ENTER, BKSP = 0x7b, 0x7c, 0x7e, 0x7f, 0x6c, 0x6d
PRTSC, PAUSE = 0x20, 0x0a
# The matrix, line by line: PS/2 set 2 codes, -1 where a key is absent.
KEYS = [-1, 5, -1, -1, -1, 0x12, -1, -1,  3, 0x14, PAUSE, -1, -1, -1, -1, -1,
        0x16, 0x0e, 0x15, 0x1c, 0x1a, 0x0d, 0x76, -1,  9, -1, -1, -1, -1, E+0x70, -1, -1,
        E+0x7c, -1, -1, 0x2a, -1, -1, 0x78, -1,  0x1e, -1, 0x1d, 0x1b, 0x22, 0x58, 0x7e, -1,
        -1, 6, -1, -1, -1, -1, -1, E+0x69,  0x26, -1, 0x24, 0x23, 0x21, 4, 0x0c, -1,
        -1, E+0x71, -1, -1, 7, -1, 0x29, -1,  0x46, 0x0a, 0x44, 0x4b, 0x49, 0x83, -1, 0x14,
        0x3d, 0x36, 0x3c, 0x3b, 0x3a, 0x35, 0x33, 0x31,  0x25, 0x2e, 0x2d, 0x2b, 0x2a, 0x2c, 0x34, 0x32,
        0x3e, 0x55, 0x43, 0x42, 0x41, 0x5b, 0x0b, -1,  -1, 1, -1, -1, 0x5a, 0x66, -1, -1,
        0x45, 0x4e, 0x4d, 0x4c, 0x5d, 0x54, 0x52, 0x4a,  -1, -1, -1, E+0x75, E+0x6b, -1, E+0x72, E+0x74]
PLAIN = [k for k, c in enumerate(KEYS) if c >= 0 and k not in (PAUSE, PRTSC)]


class Run:
    """One scenario: .keys [(ms, code, down)], .reports, .pages, .log"""
    def __init__(self, lines, image=IMAGE):
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
            f.write('\n'.join(lines) + '\n')
        self.log = subprocess.run([EMU, image, f.name], capture_output=True, text=True, timeout=200).stdout
        os.unlink(f.name)
        self.bytes, self.pages, self.reports, self.keys, self.osd, self.pins = [], [], [], [], [], []
        page = None
        for l in self.log.split('\n'):
            if re.match(r'\s+\|', l):
                page[1].append(l.strip()[1:-1])
                continue
            m = re.match(r'\s*([\d.]+)  (.*)', l)
            if not m:
                continue
            t, v = float(m[1]), m[2]
            if v.startswith('PS2 -> '):
                assert 'BAD' not in v, l
                self.bytes.append((t, int(v[7:9], 16)))
            elif v.startswith('OSD screen'):
                assert v.endswith('ok'), l
                page = (t, [])
                self.pages.append(page)
            elif v.startswith('OSD cmd'):
                self.osd.append((t, v[8:]))
            elif re.match(r'P\d\.\d=', v):
                self.pins.append((t, v))
            assert 'overwritten' not in v and 'WATCHDOG' not in v and 'framing' not in v and 'bad xdata' not in v, l
        m = re.search(r'bit period ([\d.]+)\.\.([\d.]+) us; timer interrupt up to ([\d.]+) us; stack up to (\w+)', self.log)
        self.period, self.interrupt, self.stack = (float(m[1]), float(m[2])), float(m[3]), int(m[4], 16)
        # The FPGA restarts a frame after 100 us without a clock edge.
        assert self.period[1] < 95 and self.interrupt < 30 and self.stack < 0xc0, m[0]
        self.decode()

    def decode(self):
        ext = rel = False
        bits, count, skip = 0, None, 0
        for i, (t, b) in enumerate(self.bytes):
            if skip:
                skip -= 1
            elif b == 0xe1:
                assert [v for _, v in self.bytes[i:i+8]] == [0xe1, 0x14, 0x77, 0xe1, 0xf0, 0x14, 0xf0, 0x77]
                skip = 7
                self.keys.append((t, 'pause', True))
            elif b == 0xe0:
                ext = True
            elif b == 0xf0:
                rel = True
            else:
                if ext and b == 0x12:
                    bits, count = 0, 0
                elif ext and b == 0x59:
                    if count is not None:
                        bits, count = bits << 1 | (not rel), count + 1
                        if count == 24:
                            a, v, c = bits >> 16, bits >> 8 & 255, bits & 255
                            assert a ^ v ^ 0xa5 == c, 'report check'
                            self.reports.append((t, a >> 1, a & 1, 2500 + 10 * v))
                            count = None
                else:
                    self.keys.append((t, b + E * ext, not rel))
                ext = rel = False

    def makes(self):
        return [c for _, c, d in self.keys if d]

    def events(self):
        return [(c, d) for _, c, d in self.keys]

    def held(self):
        h = set()
        for _, c, d in self.keys:
            if d:
                h.add(c)
            else:
                assert c in h, f'release of {c:x} without a press'
                h.discard(c)
        return h - {'pause'}


def tap(t, k, ms=60):
    return [f'{t} tap {k:x} {ms}']


def fn(t, k, ms=60):
    return [f'{t} down 0', f'{t+40} tap {k:x} {ms}', f'{t+60+ms} up 0']


def same(a, b):
    assert a == b, f'\n   got      {a}\n   expected {b}'


def every_key():
    L, want = [], []
    for i, k in enumerate(range(1, 128)):
        L += tap(300 + 150 * i, k)
        c = KEYS[k]
        if k == PAUSE:
            want.append(('pause', True))
        elif c >= 0:
            want += [(c, True), (c, False)]
    r = Run(L + ['19600 end'])
    same(r.events(), want)
    text = ' '.join(f'{b:02x}' for _, b in r.bytes)
    assert 'e0 12 e0 7c e0 f0 7c e0 f0 12' in text, 'Print Screen'


def fn_keys():
    L, want = [], []
    for i, (k, c) in enumerate([(LEFT, E+0x6c), (RIGHT, E+0x69), (UP, E+0x7d), (DOWN, E+0x7a), (0x44, 7), (0x13, None), (0x12, None)]):
        L += fn(300 + 200 * i, k)
        want += [(c, True), (c, False)] if c else []
    # Fn released first, and Fn pressed while a key is held
    L += ['2000 down 0', f'2040 down {UP:x}', '2100 up 0', f'2200 up {UP:x}', f'2300 down {UP:x}', '2340 down 0', f'2400 up {UP:x}', '2440 up 0']
    want += [(E+0x7d, True), (E+0x7d, False), (E+0x75, True), (E+0x75, False)]
    r = Run(L + ['2600 end'])
    same(r.events(), want)
    r = Run(fn(300, 0x10) + fn(600, 0x38) + fn(900, 0x5a) + fn(2200, 0x10) + ['2600 end'])
    same([v for _, v in r.pins if v[:4] in ('P5.2', 'P3.4', 'P5.4')][2:], ['P5.2=1', 'P3.4=1', 'P5.4=0', 'P5.4=1', 'P5.2=0'])
    t = [t for t, v in r.pins if v[:4] == 'P5.4']
    assert 990 < t[1] - t[0] < 1010 and not r.keys


def repeats():
    for hold, k, c in ((None, 0x13, 0x1c), (SHIFT, 0x13, 0x1c), (SHIFT, 0x63, 0x42), (CTRL, 0x3c, 0x21)):
        r = Run(([f'300 down {hold:x}'] if hold else []) + [f'350 down {k:x}', f'1500 up {k:x}'] + ([f'1600 up {hold:x}'] if hold else []) + ['1900 end'])
        t = [t for t, v, d in r.keys if d and v == c]
        assert len(t) in (13, 14) and 455 < t[1] - t[0] < 470 and all(55 < b - a < 62 for a, b in zip(t[1:], t[2:])), t
        assert not r.held() and r.makes().count(KEYS[hold] if hold else None) == (1 if hold else 0)
    # The newest key repeats, modifiers never do, Fn+Up repeats Page Up
    r = Run(['300 down 13', '400 down 2b', '1200 up 2b', '1800 up 13', '2000 down 5', '3000 up 5', '3100 down 0', f'3140 down {UP:x}', '4000 up 0', f'4050 up {UP:x}', '4300 end'])
    m = r.makes()
    assert m.count(0x1c) == 1 and m.count(0x1b) > 5 and m.count(0x12) == 1 and m.count(E+0x7d) > 5 and E+0x75 not in m and not r.held(), m


def phantom_keys():
    # A = line 2 row 3, W = line 5 row 2, S = line 5 row 3; the fourth corner is Q.
    r = Run(['300 down 13', '400 down 2b', '500 down 2a', '700 up 13', '800 up 2b', '900 up 2a', '1100 end'])
    same([c for c in r.makes()][:3], [0x1c, 0x1b, 0x1d])
    assert 0x15 not in r.makes() and not r.held()
    t = [t for t, c, d in r.keys if c == 0x1d and d]
    assert t[0] > 700, 'W was ambiguous until A was released'


def bounce():
    L = []
    for i in range(10):
        t = 300 + 200 * i
        L += [f'{t} down 13', f'{t+1} up 13', f'{t+2} down 13', f'{t+3.5} up 13', f'{t+5} down 13',
              f'{t+80} up 13', f'{t+81} down 13', f'{t+82} up 13', f'{t+84} down 13', f'{t+85} up 13']
    r = Run(L + ['2500 end'])
    same(r.events(), [(0x1c, True), (0x1c, False)] * 10)


def low_battery():
    L = ['0 chg 0', '0 batt 3150']
    L += [l for i in range(60) for l in tap(4800 + 137 * i, 0x13)]
    r = Run(L + ['13500 chg 1', '16000 end'])
    same(r.events(), [(0x1c, True), (0x1c, False)] * 60)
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
    same(r.events(), [(0x1c, True), (0x1c, False), (0x15, True), (0x15, False)])
    p = [x for _, x in r.pages]
    assert re.match(r'Battery  :  2\d% 37\d\d mV', p[0][0]) and 'Not charging' in p[0][1] and 'OFF' in p[0][3] and 'LCD' in p[0][2], p[0]
    assert 'ON ' in p[-1][3] and 'VGA  ' in p[-1][2], p[-1]
    assert r.pages[0][0] < 700, 'the page opens at once'
    same([v for _, v in r.osd], ['F0', 'A3', '93'])
    same([v for _, v in r.pins if v.startswith('P5.1')], ['P5.1=0', 'P5.1=1'])
    r = Run(fn(300, 8) + fn(2000, 8) + tap(2600, 0x12) + ['3000 end'])        # the same keys close it
    same(r.events(), [(0x15, True), (0x15, False)])


def monitor_menu():
    L = fn(300, 0x3e)
    for i, k in enumerate((UP, DOWN, LEFT, RIGHT, ENTER, BKSP, 0x13)):
        L += tap(600 + 150 * i, k)
    r = Run(L + tap(1800, ESC) + tap(2000, 0x13) + ['2300 end'])
    same([v for _, v in r.osd if v[0] == 'A'], ['A0', 'A2', 'A1', 'A1', 'A2', 'A0', 'A4', 'A3'])
    same([v for _, v in r.osd if v[0] == '9'], ['90', '92', '91', '91', '92', '90', '94', '93'])
    same(r.events(), [(0x1c, True), (0x1c, False)])
    r = Run(fn(300, 0x3e) + tap(31500, 0x13) + ['32000 end'])                 # closes alone after 30 s
    same([v for _, v in r.osd if v[0] == 'A'], ['A0', 'A3'])
    same(r.events(), [(0x1c, True), (0x1c, False)])
    r = Run(fn(300, 8) + fn(1000, 0x3e) + fn(1400, 0x3d) + ['3000 end'])      # from page to page
    same([v for _, v in r.osd if v[0] == 'A'], ['A3', 'A0', 'A3'])
    assert 'Key mapping' in r.pages[-1][1][0]


def mapping():
    names = ['Ctrl', 'KANA', 'HOME', 'GRAPH', 'SELECT', 'Alt']
    codes = [0x14, 0x83, E+0x6c, 0x0b, 0x0a, 0x11]
    for k, row, address, default in ((RCTRL, 2, 0x100, 0), (INS, 3, 0x300, 0), (KANA, 4, 0x400, 1)):
        n, c = list(names), list(codes)
        if k != RCTRL:
            n[0], c[0] = 'INS', E+0x70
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


def host_commands():
    def talk(*lines):
        r = Run([f'{300 + 50 * i} {l}' for i, l in enumerate(lines)] + [f'{600 + 50 * len(lines)} end'])
        return [b for _, b in r.bytes]
    same(talk('host ff'), [0xfa, 0xaa])
    same(talk('host f2'), [0xfa, 0xab, 0x83])
    same(talk('host ee'), [0xee])
    same(talk('host ed', 'host 7'), [0xfa, 0xfa])
    same(talk('host f0', 'host 0'), [0xfa, 0xfa, 2])
    same(talk('host f0', 'host 2'), [0xfa, 0xfa])
    same(talk('host f2 bad'), [0xfe])
    same(talk('host f2', 'host fe'), [0xfa, 0xab, 0x83, 0x83])
    same(talk('host ed', 'host f2'), [0xfa, 0xfa, 0xab, 0x83])
    same(talk('host ec'), [0xfe])
    same(talk('host f5', 'tap 13 30', 'host f4', 'tap 13 30'), [0xfa, 0xfa, 0x1c, 0xf0, 0x1c])
    r = Run(['300 host f3', '320 host 0', '400 down 13', '1000 up 13', '1100 end'])     # 250 ms, 30 a second
    t = [t for t, c, d in r.keys if d and c == 0x1c]
    assert 245 < t[1] - t[0] < 260 and 32 < t[2] - t[1] < 36, t
    # A command in the middle of typing, and a host that holds the clock.
    r = Run([l for i in range(8) for l in tap(300 + 40 * i, 0x50 + i, 30)] + ['430 host ee', '800 end'])
    b = [b for _, b in r.bytes]
    b.remove(0xee)
    same(b, [x for i in range(8) for x in (KEYS[0x50 + i], 0xf0, KEYS[0x50 + i])] if b[1] == 0xf0 else b)
    assert not {c for c in (KEYS[0x50 + i] for i in range(8))} - set(b)


def host_inhibits():
    # Typing goes on while the host holds the clock: every event arrives later.
    L = ['301.3 inhibit 1']
    want = []
    for i, k in enumerate((0x13, 0x2b, 0x3b, 0x5b, UP, 0x64)):
        L += tap(310 + 70 * i, k, 40)
    L += ['800 inhibit 0', '1500 end']
    r = Run(L)
    assert len(r.makes()) >= 4 and not r.held() and min(t for t, _ in r.bytes) > 800, r.events()
    L = [f'{300 + 7.3 * i:.2f} inhibit {1 - i % 2}' for i in range(80)]
    L = sorted(L + [l for i in range(6) for l in tap(310 + 90 * i, 0x13)], key=lambda l: float(l.split()[0]))
    r = Run(L + ['1500 end'])
    same(r.events(), [(0x1c, True), (0x1c, False)] * 6)


def external_keyboard():
    r = Run(['300 down 13', '320 down 5'] + fn(400, 0x58) + tap(700, 0x12) + ['800 up 13', '820 up 5'] + fn(1000, 0x38) + fn(1300, 0x58) + tap(1600, 0x12) + ['2000 end'])
    same(sorted(r.events()[:4], key=str), sorted([(0x1c, True), (0x12, True), (0x1c, False), (0x12, False)], key=str))
    same(r.events()[4:], [(0x15, True), (0x15, False)])
    same([v for _, v in r.pins if v.startswith(('P5.0', 'P3.4'))][1:], ['P5.0=0', 'P3.4=1', 'P5.0=1'])


def battery_report():
    last = -1
    for mv in range(2900, 4301, 100):
        for vcc in ((3300, 3200) if mv == 3700 else (3300,)):
            r = Run([f'0 batt {mv}', f'0 vcc {vcc}', '0 chg 0', '2500 end'])
            (_, pc, chg, v), = r.reports
            assert abs(v - mv) <= 15 and chg == 0, (mv, vcc, v)
            if vcc == 3300:
                assert pc >= last
                last = pc
            assert mv > 3200 or pc == 0
            assert mv < 4200 or pc == 100
    # A change of the charge line is sent in about two seconds, else every ten.
    r = Run(['0 chg 0', '0 batt 3800', '6000 chg 1', '30000 end'])
    t = [t for t, *_ in r.reports]
    same([c for _, _, c, _ in r.reports][:3], [0, 1, 1])
    assert 6000 < t[1] < 6800 and 9800 < t[2] - t[1] < 10800, t
    # Keys typed during a report pass at once, and the report stays whole.
    r = Run(['0 batt 3800'] + [l for i in range(12) for l in tap(1900 + 50 * i, 0x50 + i % 8, 25)] + ['3000 end'])
    assert len(r.reports) == 1 and len(r.keys) == 24 and not r.held()
    for i, t in enumerate(t for t, _, d in r.keys if d):
        assert t - (1900 + 50 * i) < 25, 'delay of a key'


def usb_serial():
    r = Run(['0 batt 3712', '0 chg 1', '1500 ser 3f', '2000 end'])
    m = re.search(r'USB: keyboard [\d.]+: battery (\d+) mV, (\d+)%, charging', r.log)
    assert m and abs(int(m[1]) - 3712) < 15, r.log[-500:]
    sync = [f'{1000 + 30 * i} ser 7f' for i in range(9)]
    assert 'boot ROM' not in Run(sync + ['1300 ser 41', '1330 ser 7f', '2000 end']).log
    assert 'boot ROM' in Run(sync + ['1300 ser 7f', '2000 end']).log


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
    for c in x.makes():
        got[c] = got.get(c, 0) + 1
    same({c: got.get(c, 0) >= n for c, n in want.items()}, {c: True for c in want})
    assert not x.held() and sum(got.values()) - sum(want.values()) < 12


TESTS = [every_key, fn_keys, repeats, phantom_keys, bounce, low_battery, status_page, monitor_menu, mapping,
         host_commands, host_inhibits, external_keyboard, battery_report, usb_serial, random_typing]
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
