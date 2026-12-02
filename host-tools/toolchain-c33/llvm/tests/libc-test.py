#!/usr/bin/env python3
"""Build musl's libc-test with the C33 LLVM toolchain, for run.py libc.

  libc-test.py [--src DIR] [--sysroot DIR] [--output DIR]

Every program is compiled by clang and linked by ld.lld, dynamic and
static, with libc-test's own Makefile, against the sysroot's musl (by
default WORK/llvm-sysroot, musl built by clang) and compiler-rt; the
dlopen tests' libraries are lld shared libraries.  The output directory
holds what linux/upstream-tests/run.py takes as --binaries:

  python3 linux/upstream-tests/run.py libc --binaries DIR --output RESULTS

SRC is a checkout of libc-test at the revision build.py pins.
"""
import argparse
import hashlib
import json
import subprocess
import tarfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TC = HERE.parent.parent
ROOT = TC.parent.parent
WORK = TC / 'work'
BIN = WORK / 'llvm-build/bin'
REVISION = '63e36e934e8f2bedf645303a90b64098e2af6c8f'
# libc-test's own settings, as build.py writes them, with clang's error for
# a chained comparison (musl/pleval) back to a warning.
CONFIG = """CFLAGS += -pipe -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wno-unused-function -Wno-missing-braces -Wno-unused -Wno-overflow
CFLAGS += -Wno-error=parentheses
CFLAGS += -Wno-unknown-pragmas -fno-builtin -frounding-math
CFLAGS += -Werror=implicit-function-declaration -Werror=implicit-int -Werror=pointer-sign -Werror=pointer-arith
LDFLAGS += -Wl,-z,stack-size=262144
LDLIBS += -lpthread -lm -lrt
"""


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--src', type=Path, default=WORK / 'libc-test')
    ap.add_argument('--sysroot', type=Path, default=WORK / 'llvm-sysroot')
    ap.add_argument('--output', type=Path, default=WORK / 'libc-test-llvm')
    ap.add_argument('--jobs', default='4')
    args = ap.parse_args()
    src, out = args.src.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cc = f'{BIN}/clang --target=c33-unknown-linux-musl --sysroot={args.sysroot.resolve()}'
    (src / 'config.mak').write_text(f'CC = {cc}\n' + CONFIG)
    make = ['make', '-C', str(src), f'AR={BIN}/llvm-ar', f'RANLIB={BIN}/llvm-ranlib']
    subprocess.run([*make, 'clean'], capture_output=True)
    listing = subprocess.check_output([*make, '-s', 'debug'], text=True)
    names = {k: v.split() for k, _, v in (l.partition(' ') for l in listing.splitlines())}
    bins = names['BINS']
    libs = [x for x in names['LIBS'] if x.endswith('.so')]
    with (out / 'build.log').open('w') as log:
        build_exit = subprocess.run(['nice', '-n', '19', *make, '-k', '-j', args.jobs,
                                     *bins, *libs],
                                    stdout=log, stderr=subprocess.STDOUT).returncode
    entries, built = [], []
    for binary in bins:
        path = src / binary
        ok = path.is_file() and path.read_bytes()[:4] == b'\x7fELF'
        entries.append({'name': binary.removeprefix('src/').removesuffix('.exe'),
                        'directory': 'libc-test', 'command': './' + binary,
                        'status': 'BUILT' if ok else 'BUILD_ERROR',
                        'binary_sha256': sha(path) if ok else None})
        if ok:
            built.append(path)
    subprocess.run([*cc.split(), '-static', '-O2', '-Wall', '-Werror',
                    ROOT / 'linux/upstream-tests/supervise.c', '-o', out / 'super.bin'],
                   check=True)
    with tarfile.open(out / 'suite.tar.gz', 'w:gz', format=tarfile.USTAR_FORMAT) as archive:
        for path in built + [src / x for x in libs if (src / x).is_file()]:
            archive.add(path, arcname='libc-test/' + str(path.relative_to(src)))
    manifest = {'libc_test_revision': REVISION, 'compiler': cc, 'busybox': [],
                'libc': entries, 'libc_build_exit': build_exit,
                'archive_sha256': sha(out / 'suite.tar.gz'),
                'supervisor_sha256': sha(out / 'super.bin')}
    (out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'libc-test: {len(bins)} programs, {len(built)} built')
    for e in entries:
        if e['status'] != 'BUILT':
            print('  build error:', e['name'])


if __name__ == '__main__':
    main()
