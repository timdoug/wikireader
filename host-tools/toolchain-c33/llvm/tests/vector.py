#!/usr/bin/env python3
"""Compare vector code on the CPU model of the emulator with the build machine.

  vector.py [LLVM_BIN [WORK]]

Builds vector/ops.cc and vector/swgl.cc for the extended core, where vector/run.c
runs them, and for the build machine with vector/main.c, and compares the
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


def run(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, timeout=120, **kw)


run('make', '-s', '-C', emulator, 'src/c33.o', 'src/frontend.o', 'src/model.o')
run('cc', '-O2', '-flto', '-o', work / 'run', HERE / 'vector/run.c',
    *(emulator / 'src' / f'{o}.o' for o in ('c33', 'frontend', 'model')))

SOURCES = [HERE / 'vector' / f'{s}.cc' for s in ('ops', 'swgl')]
objects = [work / f'{s.stem}-vector.o' for s in SOURCES]
for source, o in zip(SOURCES, objects):
    run(llvm / 'clang++', TARGET, '-O2', '-ffreestanding', '-DFREESTANDING',
        '-fno-builtin-memset', '-fno-exceptions', '-ffp-contract=off',
        '-c', source, '-o', o)
run(llvm / 'ld.lld', '-static', '--image-base=0x10000', *objects, '-o', work / 'vector')
run('c++', '-O1', '-ffp-contract=off', '-Wno-psabi', *SOURCES, '-x', 'c',
    HERE / 'vector/main.c', '-o', work / 'native')
results = []
for command in ([work / 'native'], [work / 'run', work / 'vector']):
    r = run(*command, capture_output=True)
    print(f'{command[-1].name}: {len(r.stdout)} bytes, {r.stderr.decode().strip()}')
    results.append(r.stdout)
if results[0] != results[1]:
    at = next(i for i, (a, b) in enumerate(zip(*results)) if a != b)
    sys.exit(f'FAILED: the results differ from byte {at}')

for source in ('ops', 'swgl'):
    o = work / f'{source}-vector.o'
    text = run(llvm / 'llvm-objdump', '-d', '--no-show-raw-insn', '--no-leading-addr',
               o, capture_output=True, text=True).stdout
    lines = [l.strip() for l in text.splitlines() if l.strip().startswith('v')]
    s = work / 'back.s'
    s.write_text('\n'.join(lines) + '\n')
    run(llvm / 'llvm-mc', '-triple=c33mmu-unknown-linux-musl',
        '-filetype=obj', s, '-o', work / 'back.o')
    again = run(llvm / 'llvm-objdump', '-d', '--no-show-raw-insn', '--no-leading-addr',
                work / 'back.o', capture_output=True, text=True).stdout
    if [l.strip() for l in again.splitlines() if l.strip().startswith('v')] != lines:
        sys.exit('FAILED: the assembler changes ' + source)
    print(f'{source}: {len(lines)} vector instructions assemble to themselves')
print('passed')
