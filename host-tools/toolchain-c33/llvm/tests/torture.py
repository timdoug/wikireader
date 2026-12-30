#!/usr/bin/env python3
"""GCC's execute torture tests, built by the C33 clang and run in wremu.

  torture.py [--opt=-O2] [--jobs N] [--only NAME...] [--keep]

Each gcc.c-torture/execute source is compiled with clang, linked by ld.lld
with the freestanding test runtime of ../../tests/runtime (the DejaGnu
board's: crt0, setjmp, test services, test.lds) and LLVM's runtimes, and
run in wremu.  These are compiler output, so they run with --bare-elf.  A
test passes when it reaches the exit breakpoint with %r4 == 0; %r4 ==
0xdead is abort().

A source that fails to compile is counted apart: clang lacks some GNU C
(nested functions, for one), and the reasons are listed.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
TC = HERE.parent.parent
ROOT = TC.parent.parent
WORK = TC / 'work'
BIN = WORK / 'llvm-build/bin'
RT = WORK / 'llvm-runtimes'
# compiler-rt's builtins, where clang finds them (runtimes.sh)
BUILTINS = subprocess.run([BIN / 'clang', '--target=c33-unknown-elf', '-print-libgcc-file-name'],
                          check=True, capture_output=True, text=True).stdout.strip()
TESTRT = TC / 'tests/runtime'
SRC = WORK / 'gcc-16.2.0/gcc/testsuite/gcc.c-torture/execute'
WREMU = ROOT / 'emulator/wremu'
LIMIT = 3200000000
TARGET = ['--target=c33-unknown-elf']
# Old C as GCC's torture driver compiles it: -w, and the errors newer C
# makes of implicit declarations and conversions back to warnings.
CFLAGS = ['-w', '-Wno-error=implicit-function-declaration',
          '-Wno-error=implicit-int', '-Wno-error=int-conversion',
          '-Wno-error=incompatible-pointer-types', '-Wno-error=return-type',
          '-Wno-error=incompatible-function-pointer-types',
          '-I' + str(TESTRT / 'include'),
          '-I' + str(ROOT / 'samo-lib/mini-libc/include')]


def run(cmd, **kw):
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True,
                          errors='replace', **kw)


def shim_dir(work):
    """The runtime's stdint.h wraps GCC's stdint-gcc.h; clang's own stdint.h
    is the same header."""
    d = work / 'shim'
    d.mkdir(parents=True, exist_ok=True)
    res = run([BIN / 'clang', '-print-resource-dir']).stdout.strip()
    # Clang's header, as a freestanding compile would read it: in hosted mode
    # it goes on to the next stdint.h on the path, the board's again.
    (d / 'stdint-gcc.h').write_text(
        '#pragma push_macro("__STDC_HOSTED__")\n#undef __STDC_HOSTED__\n'
        '#define __STDC_HOSTED__ 0\n'
        f'#include "{res}/include/stdint.h"\n'
        '#pragma pop_macro("__STDC_HOSTED__")\n')
    return d


def build_runtime(out, opt):
    out.mkdir(parents=True, exist_ok=True)
    grifo = ROOT / 'samo-lib/grifo'
    common = [*TARGET, '-I' + str(TESTRT / 'include'), '-I' + str(SHIM),
              '-I' + str(ROOT / 'samo-lib/mini-libc/include'),
              '-I' + str(grifo / 'src'), '-I' + str(grifo / 'common'),
              '-fgnu89-inline', '-O0', '-w']
    jobs = [([BIN / 'clang', *TARGET, '-c', TESTRT / 'crt0.s', '-o', out / 'crt0.o']),
            ([BIN / 'clang', *TARGET, '-c', TESTRT / 'setjmp.s', '-o', out / 'setjmp.o']),
            ([BIN / 'clang', *common, '-c', TESTRT / 'runtime.c', '-o', out / 'runtime.o']),
            ([BIN / 'clang', *common, '-c', grifo / 'src/memory.c', '-o', out / 'memory.o'])]
    for cmd in jobs:
        r = run(cmd)
        if r.returncode:
            sys.exit(f'runtime build failed: {" ".join(map(str, cmd))}\n{r.stderr}')
    return [out / n for n in ('crt0.o', 'setjmp.o', 'runtime.o', 'memory.o')]


# Sources the GCC DejaGnu board (../../tests/dejagnu/c33-sim.exp) also
# reports unsupported: runtime the WikiReader's mini-libc omits.
RUNTIME_GAPS = {
    '920501-8': 'mini-libc omits floating-point printf',
    '930513-1': 'mini-libc omits floating-point printf',
    '920810-1': 'mini-libc omits %g floating-point printf',
    '20020312-2': 'the test has no C33 PIC-register definition',
    'pr118224': 'the test allocator accepts overflowing sizes',
}
# Where clang's C differs from GCC's on purpose, on every target: GCC-only
# attributes clang ignores, and bit-fields wider than int, which GCC gives a
# type of their own width and clang promotes.
CLANG_DIVERGENCE = {
    'alias-1': 'optimize attribute', 'pr79043': 'optimize attribute',
    '20230630-2': 'scalar_storage_order', '20230630-4': 'scalar_storage_order',
    'bitfld-3': 'GCC bit-field width types', 'bitfld-5': 'GCC bit-field width types',
    'pr32244-1': 'GCC bit-field width types', 'pr34971': 'GCC bit-field width types',
    # GCC turns __printf_chk into puts or putchar; clang leaves the call.
    'printf-chk-1': '__printf_chk folding', 'fprintf-chk-1': '__printf_chk folding',
    'vprintf-chk-1': '__printf_chk folding', 'vfprintf-chk-1': '__printf_chk folding',
    # clang keeps a function whose label address is taken out of line.
    '990208-1': 'inlining with label addresses',
    # An uninitialized variable and a missing return value, undefined
    # behaviour that clang optimizes on.
    '921202-1': 'undefined behaviour',
    # A float of 2^31 converted to int, out of range and undefined: clang
    # folds main to unreachable, and what follows it in memory runs.
    '20031003-1': 'out-of-range float conversion',
}

# Divergences at -O0 only: GCC removes this dead call even unoptimized.
CLANG_DIVERGENCE_O0 = {
    'medce-1': 'dead code removal at -O0',
}

# The options a test asks for in dg-options or dg-additional-options.
DG_OPTIONS = re.compile(r'dg-(?:additional-)?options\s+\{?\s*"([^"]*)"')
# Undefined symbols that are missing runtime or GCC-only builtins rather
# than a compiler fault: such a link is unsupported.
UNSUPPORTED_SYMBOLS = re.compile(
    r'^(__builtin_(exit|puts|apply|apply_args|va_arg_pack|mul_overflow_p|isinf[fl]?)'
    r'|f(open|close|scanf|reopen)|perror|remove|tmpnam|pow|floor|debug)$')


def one(src, opt, rtobjs, work, keep):
    name = src.stem
    if name in RUNTIME_GAPS:
        return name, 'unsupported', RUNTIME_GAPS[name]
    if name in CLANG_DIVERGENCE:
        return name, 'clang-differs', CLANG_DIVERGENCE[name]
    if opt == '-O0' and name in CLANG_DIVERGENCE_O0:
        return name, 'clang-differs', CLANG_DIVERGENCE_O0[name]
    extra = DG_OPTIONS.findall(src.read_text(errors='replace'))
    extra = [f for opts in extra for f in opts.split()]
    d = Path(tempfile.mkdtemp(prefix=name + '-', dir=work))
    obj, prog = d / 'test.o', d / 'test.elf'
    r = run([BIN / 'clang', *TARGET, opt, *CFLAGS, *extra, '-I' + str(src.parent),
             '-c', src, '-o', obj], timeout=300)
    if r.returncode:
        first = next((l for l in r.stderr.splitlines() if 'error' in l), r.stderr[:200])
        return name, 'compile', re.sub(r'^.*?error: ', '', first)
    r = run([BIN / 'ld.lld', '-static', '-T', TESTRT / 'test.lds', *rtobjs, obj,
             RT / 'libc.a', BUILTINS, RT / 'libc.a',
             '-o', prog], timeout=300)
    if r.returncode:
        undef = sorted(set(re.findall(r'undefined symbol: (\S+)', r.stderr)))
        if undef and all(UNSUPPORTED_SYMBOLS.match(u) for u in undef):
            return name, 'unsupported', ' '.join(undef)
        return name, 'link', ' '.join(undef) or r.stderr[:200]
    try:
        r = run([WREMU, '-n', LIMIT, '-b', '0x10000002', '--bare-elf', prog],
                timeout=600)
    except subprocess.TimeoutExpired:
        return name, 'fail', 'host timeout'
    pc = re.search(r'^pc=([0-9a-f]+)', r.stdout, re.M)
    r4 = re.search(r'^r4\s+([0-9a-f]+)', r.stdout, re.M)
    if not keep:
        subprocess.run(['rm', '-rf', str(d)])
    if pc and r4 and pc.group(1) == '10000002' and r4.group(1) == '00000000':
        return name, 'pass', ''
    if pc and r4 and r4.group(1) == '0000dead':
        return name, 'fail', 'abort()'
    reason = 'instruction limit' if 'instruction limit' in r.stdout else (
        f'exit {r4.group(1)}' if r4 else 'no register dump')
    return name, 'fail', reason


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--opt', default='-O2')
    ap.add_argument('--jobs', type=int, default=int(os.environ.get('JOBS', 4)))
    ap.add_argument('--only', nargs='*')
    ap.add_argument('--keep', action='store_true')
    ap.add_argument('--work', type=Path, default=Path('/tmp/c33-torture'))
    args = ap.parse_args()
    work = args.work / args.opt.lstrip('-')
    work.mkdir(parents=True, exist_ok=True)
    global SHIM
    SHIM = shim_dir(work)
    CFLAGS.insert(CFLAGS.index('-I' + str(TESTRT / 'include')) + 1, '-I' + str(SHIM))
    rtobjs = build_runtime(work / 'runtime', args.opt)
    sources = sorted(SRC.glob('*.c')) + sorted(Path(__file__).resolve().parent.glob('*.c'))
    if args.only:
        sources = [s for s in sources if s.stem in args.only]
    results = []
    with ThreadPoolExecutor(args.jobs) as pool:
        for res in pool.map(lambda s: one(s, args.opt, rtobjs, work, args.keep), sources):
            results.append(res)
    counts = Counter(r[1] for r in results)
    (work / 'results.txt').write_text(''.join(f'{n} {v} {why}\n' for n, v, why in results))
    print(f'{args.opt}: {len(results)} sources: ' +
          ', '.join(f'{counts[k]} {k}' for k in ('pass', 'fail', 'link', 'unsupported',
                                                 'clang-differs', 'compile')))
    for kind in ('fail', 'link'):
        for n, v, why in results:
            if v == kind:
                print(f'  {kind}: {n}: {why}')
    reasons = Counter(why for _, v, why in results if v == 'compile')
    for why, n in reasons.most_common(12):
        print(f'  compile x{n}: {why}')
    sys.exit(1 if counts['fail'] or counts['link'] else 0)


if __name__ == '__main__':
    main()
