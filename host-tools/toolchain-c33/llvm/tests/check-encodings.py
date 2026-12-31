#!/usr/bin/env python3
"""Check the C33 MC layer against GNU binutils over all 65536 16-bit words.

  check-encodings.py [--mmu] [LLVM_BIN [GNU_BIN [WORK]]]

GNU as assembles every word as .short data in a PE object, and GNU objdump
decodes it: the oracle.  Then

1. Disassembly: llvm-objdump -d of that object, word by word, against GNU
   objdump's strict (-mc33pe) decode, which rejects words that break the PE
   core's fixed opcode bits.
2. Assembly: GNU's text for every valid word, through llvm-mc, back to the
   same word.

--mmu checks the extended core instead, against the c33mmu-linux-musl
binutils in GNU_BIN.
"""
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WORK_TREE = HERE.parent.parent / 'work'
mmu = '--mmu' in sys.argv
if mmu:
    sys.argv.remove('--mmu')
cpu = '-mc33mmu' if mmu else '-mc33pe'
gnu_prefix = 'c33mmu-linux-musl-' if mmu else 'c33-epson-elf-'
triple = 'c33mmu-unknown-linux-musl' if mmu else 'c33'
bindir = Path(sys.argv[1]) if len(sys.argv) > 1 else WORK_TREE / 'llvm-build/bin'
gnubin = Path(sys.argv[2]) if len(sys.argv) > 2 else WORK_TREE / 'install/bin'
work = Path(sys.argv[3]) if len(sys.argv) > 3 else Path('/tmp/c33-encodings')
work.mkdir(parents=True, exist_ok=True)
words_s, obj, gnu_dis = work / 'allwords.s', work / 'allwords.o', work / 'allwords.dis'
words_s.write_text('\t.text\n' + ''.join(f'\t.short 0x{w:04x}\n' for w in range(65536)))
subprocess.run([gnubin / (gnu_prefix + 'as'), cpu, words_s, '-o', obj], check=True)
gnu_dis.write_text(subprocess.run([gnubin / (gnu_prefix + 'objdump'), '-d',
                                   '--no-show-raw-insn', obj], capture_output=True,
                                  text=True, check=True).stdout)

BRANCHES = {'jrgt', 'jrge', 'jrlt', 'jrle', 'jrugt', 'jruge', 'jrult',
            'jrule', 'jreq', 'jrne', 'jp', 'call'}
# objdump prints a negative sign6 as an x mnemonic with the 32-bit value.
XDISPLAY = {'xcmp': 'cmp', 'xld.w': 'ld.w', 'xand': 'and', 'xoor': 'or',
            'xxor': 'xor', 'xnot': 'not'}


MMU_SREGS = re.compile(r'%(ptbr|far|fsr|mmucr|tp|cpuid)\b')
MMU_ONLY = re.compile(
    r'(f(add|sub|mul|div|cmp|mov)\.[sd]|fcvt\.|[iu]tof\.|fto[iu]\.|'
    r'divremu\.w|mul8x4|addsat\.b|crc32\.w|c[lt]z\.w|fill\.w|'
    r'copyu?\.w|ll\.[wd]|sc\.[wd]|fence|tlbi\.)')


def gnu_words():
    words = {}
    rx = re.compile(r'^\s*([0-9a-f]+):\t(.*)$')
    for line in open(gnu_dis).read().splitlines():
        m = rx.match(line)
        if not m:
            continue
        rest = m.group(2)
        if rest.lstrip().startswith('.short'):
            continue
        strict = re.sub(r'\s+', ' ', rest[26:]).strip()
        if mmu:
            # An extended instruction prints alone, and the second column
            # names the special registers of the PE core.
            first = re.sub(r'\s+', ' ', rest if not strict else rest[:26]).strip()
            if MMU_ONLY.match(first) or MMU_SREGS.search(first):
                strict = first
            if strict.startswith('ld.w %cpuid,'):
                continue            # a read-only register
        strict = re.sub(r'\s*\(0x[0-9a-fA-F]+\)$', '', strict)
        if strict in ('', '***'):
            # ext words print only in the first column.
            first = re.sub(r'\s+', ' ', rest[:26]).strip()
            if first.startswith('ext '):
                words[int(m.group(1), 16) // 2] = first
            continue
        words[int(m.group(1), 16) // 2] = strict
    return words


def split(text):
    mn, _, ops = text.partition(' ')
    ops = [o.strip() for o in re.split(r',(?![^\[]*\])', ops)] if ops else []
    return mn, ops


def num(s):
    s = s.strip()
    try:
        return int(s, 0)
    except ValueError:
        return None


def normalize_gnu(word, text):
    mn, ops = split(text)
    if mn in XDISPLAY:
        mn = XDISPLAY[mn]
        v = num(ops[-1])
        if v is not None and v >= 0x80000000:
            v -= 1 << 32
        ops[-1] = str(v)
    base = mn[:-2] if mn.endswith('.d') else mn
    if base in BRANCHES and ops and num(ops[0]) is not None:
        v = num(ops[0]) & 0xff
        ops[0] = str(v - 256 if v >= 128 else v)
    out = []
    for o in ops:
        o = re.sub(r'0x[0-9a-fA-F]+', lambda m: str(int(m.group(0), 16)), o)
        out.append(o.replace(' ', ''))
    return mn, out


def normalize_ours(addr, text):
    mn, ops = split(text)
    base = mn[:-2] if mn.endswith('.d') else mn
    if base in BRANCHES and ops and num(ops[0]) is not None:
        ops[0] = str((num(ops[0]) - addr) // 2)
    out = []
    for o in ops:
        o = re.sub(r'0x[0-9a-fA-F]+', lambda m: str(int(m.group(0), 16)), o)
        out.append(o.replace(' ', ''))
    return mn, out


def our_disassembly(path):
    r = subprocess.run([bindir / 'llvm-objdump', '-d', '--no-show-raw-insn',
                        path], capture_output=True, text=True, check=True)
    words = {}
    rx = re.compile(r'^\s*([0-9a-f]+):\s+(\S.*)$')
    for line in r.stdout.splitlines():
        m = rx.match(line)
        if not m:
            continue
        text = re.sub(r'\s+', ' ', m.group(2)).strip()
        text = re.sub(r'\s*<.*>$', '', text)
        words[int(m.group(1), 16) // 2] = text
    return words


gnu = gnu_words()
ours = our_disassembly(obj)
print(f'GNU decodes {len(gnu)} words')

bad = []
for w in range(65536):
    g = gnu.get(w)
    o = ours.get(w)
    o_valid = bool(o) and not o.startswith('<unknown>')
    if g is None and not o_valid:
        continue
    if g is None or not o_valid:
        bad.append((w, g, o))
        continue
    if normalize_gnu(w, g) != normalize_ours(2 * w, o):
        bad.append((w, g, o))
print(f'disassembly mismatches: {len(bad)}')
for w, g, o in bad[:40]:
    print(f'  {w:04x}: gnu={g!r} ours={o!r}')

# Assembly: GNU's text back to the word.
lines, order = [], []
for w, g in sorted(gnu.items()):
    mn, ops = normalize_gnu(w, g)
    if mn == 'ext':
        continue
    lines.append(f'{mn} {", ".join(ops)}' if ops else mn)
    order.append(w)
src = work / 'allwords-gnu.s'
src.write_text('\n'.join(lines) + '\n')
r = subprocess.run([bindir / 'llvm-mc', f'-triple={triple}', '-show-encoding',
                    str(src)], capture_output=True, text=True)
encs = re.findall(r'encoding: \[0x([0-9a-f]{2}),0x([0-9a-f]{2})\]', r.stdout)
errors = [l for l in r.stderr.splitlines() if 'error' in l]
print(f'assembled {len(encs)} of {len(order)} lines, {len(errors)} errors')
for e in errors[:20]:
    print('  ', e)
asm_bad = 0
if len(encs) == len(order):
    for w, (lo, hi) in zip(order, encs):
        if int(hi + lo, 16) != w:
            asm_bad += 1
            if asm_bad <= 20:
                print(f'  {w:04x}: {lines[order.index(w)]!r} -> {hi}{lo}')
    print(f'assembly mismatches: {asm_bad}')

if bad or errors or asm_bad or len(encs) != len(order):
    sys.exit(1)

if mmu:
    # The same suffix appears with and without a prefix. Even the reserved
    # vector group must consume the suffix before scalar decoding resumes.
    mixed = work / 'mixed.o'
    subprocess.run([gnubin / (gnu_prefix + 'as'), cpu, '-o', mixed], check=True,
                   text=True, input='.text\n.short 0xc002,0xf013,0xf013,'
                                    '0xc000,0xf4c4,0xf4c4,0xc000,0xf811,0xf811\n')
    actual = {k: v.split()[0] if v else '<unknown>'
              for k, v in our_disassembly(mixed).items()}
    expected = {0: 'vadd.b', 2: 'mul8x4', 3: '<unknown>', 5: 'fadd.s',
                6: 'vld.q', 8: 'fill.w'}
    if actual != expected:
        sys.exit(f'Incorrect vector/scalar boundaries: {actual}')
