#!/usr/bin/env python3
"""GCC's execute torture tests, built by clang for the extended core's Linux.

  torture-mmu.py [--cc CLANG] [--sources DIR] [--run COMMAND] [--jobs N]
                 [FLAGS...]

Runs in the wr-linux VM. Each gcc.c-torture/execute source, the ieee ones
included, and each C file beside this script is compiled and linked with
FLAGS (-O2 by default) and run, by default through the binfmt_misc entry for
qemu-c33 with QEMU_LD_PREFIX set to the sysroot of CLANG. A test passes when
its program exits with 0.

The programs in GCC_ONLY depend on behavior of GCC that clang lacks: they
abort when clang builds them for x86-64 too.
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

GUEST = Path.home() / 'wr-linux'
GCC_ONLY = set('''20230630-2 20230630-4 990208-1 alias-1 bitfld-3
bitfld-5 fprintf-chk-1 ieee/cdivchkd ieee/cdivchkf ieee/cdivchkld pr32244-1
pr34971 pr79043 printf-chk-1 vfprintf-chk-1 vprintf-chk-1'''.split())
CFLAGS = ['-w'] + ['-Wno-error=' + w for w in (
    'implicit-function-declaration', 'implicit-int', 'int-conversion',
    'incompatible-pointer-types', 'return-type',
    'incompatible-function-pointer-types')]
DG_OPTIONS = re.compile(r'dg-(?:additional-)?options\s+\{?\s*"([^"]*)"')


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default=str(GUEST / 'llvm-mmu/install/bin/c33mmu-linux-musl-clang'))
    ap.add_argument('--sources', type=Path, help='gcc.c-torture/execute')
    ap.add_argument('--run', default='', help='a command prefix for running a program')
    ap.add_argument('--jobs', type=int, default=4)
    args, flags = ap.parse_known_args()
    flags = flags or ['-O2']
    cc = args.cc.split()
    sources = args.sources or next(
        (GUEST / 'toolchain-mmu').glob('gcc-*/gcc/testsuite/gcc.c-torture/execute'))
    cfg = Path(cc[0]).parent.parent / 'c33mmu-linux-musl/sysroot'
    env = {'QEMU_LD_PREFIX': str(cfg), **os.environ}

    def one(src):
        name = str(src.relative_to(sources).with_suffix('')) if src.is_relative_to(sources) else src.stem
        extra = [f for group in DG_OPTIONS.findall(src.read_text(errors='replace'))
                 for f in group.split() if f.startswith(('-f', '-std'))]
        exe = work / name.replace('/', '_')
        r = subprocess.run([*cc, *flags, *CFLAGS, *extra, str(src), '-lm', '-o', str(exe)],
                           capture_output=True, text=True, errors='replace')
        if r.returncode:
            crash = re.search(r'(Assertion .*|fatal error: error in backend.*)', r.stderr)
            return name, 'crash' if crash else 'compile', crash.group(1) if crash else ''
        try:
            status = subprocess.run([*args.run.split(), str(exe)], env=env, timeout=120,
                                    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL).returncode
        except subprocess.TimeoutExpired:
            status = 'timeout'
        exe.unlink()
        if status == 0:
            return name, 'pass', ''
        return name, 'gcc-only' if name in GCC_ONLY else 'fail', f'status {status}'

    paths = sorted(sources.glob('*.c')) + sorted((sources / 'ieee').glob('*.c')) \
        + sorted(Path(__file__).resolve().parent.glob('*.c'))
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(args.jobs) as pool:
        work = Path(tmp)
        results = list(pool.map(one, paths))
    counts = Counter(kind for _, kind, _ in results)
    print(' '.join(flags) + f': {len(results)} sources: ' + ', '.join(
        f'{counts[k]} {k}' for k in ('pass', 'fail', 'crash', 'gcc-only', 'compile')))
    for name, kind, why in results:
        if kind in ('fail', 'crash'):
            print(f'  {kind}: {name}: {why}')
    return 1 if counts['fail'] else 0


if __name__ == '__main__':
    sys.exit(main())
