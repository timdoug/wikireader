#!/usr/bin/env python3
"""Compare vector code with scalar code on the CPU model of the emulator.

  vector.py [LLVM_BIN [WORK]]

Builds vector/ops.cc and vector/swgl.cc for the extended core with and
without the vector instructions, runs both with vector/run.c and compares the
results. Then llvm-mc assembles the output of llvm-objdump, which has to give the
same instructions.
"""
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
llvm = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE.parent.parent / 'work/llvm-build/bin'
work = Path(sys.argv[2]) if len(sys.argv) > 2 else Path('/tmp/c33-vector')
work.mkdir(parents=True, exist_ok=True)
emulator = REPO / 'emulator'
TARGET = '--target=c33mmu-unknown-linux-musl'
VECTOR = ['-Xclang', '-target-feature', '-Xclang', '+vector']


def run(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, timeout=120, **kw)


run('make', '-s', '-C', emulator, 'src/c33.o', 'src/frontend.o', 'src/model.o')
run('cc', '-O2', '-flto', '-o', work / 'run', HERE / 'vector/run.c',
    *(emulator / 'src' / f'{o}.o' for o in ('c33', 'frontend', 'model')))

results = []
for name, flags in (('scalar', []), ('vector', VECTOR)):
    objects = []
    for source in ('ops', 'swgl'):
        o = work / f'{source}-{name}.o'
        fast = ['-ffast-math'] if source == 'swgl' else ['-ffp-contract=off']
        run(llvm / 'clang++', TARGET, '-O2', '-ffreestanding', '-fno-builtin-memset',
            '-fno-exceptions', *fast, *flags, '-c', HERE / f'vector/{source}.cc', '-o', o)
        objects.append(o)
    exe = work / name
    run(llvm / 'ld.lld', '-static', '--image-base=0x10000', *objects, '-o', exe)
    r = run(work / 'run', exe, capture_output=True)
    print(f'{name}: {len(r.stdout)} bytes, {r.stderr.decode().strip()}')
    results.append(r.stdout)
if results[0] != results[1]:
    at = next(i for i, (a, b) in enumerate(zip(*results)) if a != b)
    sys.exit(f'FAILED: the results differ from byte {at}')

for source in ('ops', 'swgl'):
    o = work / f'{source}-vector.o'
    text = run(llvm / 'llvm-objdump', '-d', '--no-show-raw-insn', '--no-leading-addr',
               '--mattr=+vector', o, capture_output=True, text=True).stdout
    lines = [l.strip() for l in text.splitlines() if l.strip().startswith('v')]
    s = work / 'back.s'
    s.write_text('\n'.join(lines) + '\n')
    run(llvm / 'llvm-mc', '-triple=c33mmu-unknown-linux-musl', '-mattr=+vector',
        '-filetype=obj', s, '-o', work / 'back.o')
    again = run(llvm / 'llvm-objdump', '-d', '--no-show-raw-insn', '--no-leading-addr',
                '--mattr=+vector', work / 'back.o', capture_output=True, text=True).stdout
    if [l.strip() for l in again.splitlines() if l.strip().startswith('v')] != lines:
        sys.exit('FAILED: the assembler changes ' + source)
    print(f'{source}: {len(lines)} vector instructions assemble to themselves')
print('passed')
