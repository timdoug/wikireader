#!/usr/bin/env python3
"""Write a development tree's changes back into files/ and patches/.

  update-port.py [TREE]

TREE (default ../work/llvm-src) is a git checkout whose HEAD is the pristine
llvm-project tarball.  Files TREE adds are copied whole into files/; its
changes to upstream's files are diffed into the patch that owns the file,
as PATCH_FILES says, keeping each patch's header (From, Subject, message).
A file can be split over two patches by STEPS: the first patch takes the
change up to an intermediate text, the second the rest.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TREE = Path(sys.argv[1] if len(sys.argv) > 1 else HERE.parent / 'work/llvm-src').resolve()

PATCHES = {
    'fixes/0005-lld-a-section-at-an-address-takes-no-memory-region.patch':
        lambda p: p == 'lld/ELF/LinkerScript.cpp',
    'fixes/0007-SimplifyCFG-count-what-a-select-costs-past-a-basic-instruction.patch':
        lambda p: p == 'llvm/lib/Transforms/Utils/SimplifyCFG.cpp',
    'fixes/0008-CodeGenPrepare-leave-a-branch-condition-select-to-SelectionDAG.patch':
        lambda p: p == 'llvm/lib/CodeGen/CodeGenPrepare.cpp',
    'fixes/0009-SelectionDAG-elide-an-argument-copy-only-from-one-stack-object.patch':
        lambda p: p == 'llvm/lib/CodeGen/SelectionDAG/SelectionDAGBuilder.cpp',
    'fixes/0010-GlobalOpt-keep-a-variable-of-another-module-in-writable-data.patch':
        lambda p: p == 'llvm/lib/Transforms/IPO/GlobalOpt.cpp',
    'fixes/0011-SelectionDAG-respect-noimplicitfloat-when-merging-copies.patch':
        lambda p: p == 'llvm/lib/CodeGen/SelectionDAG/DAGCombiner.cpp',
    'port/0001-llvm-add-the-Seiko-Epson-C33-target.patch': lambda p: p.startswith('llvm/'),
    'port/0002-clang-add-the-C33-target.patch': lambda p: p.startswith('clang/'),
    'port/0003-lld-add-the-C33-target.patch': lambda p: p.startswith('lld/'),
    'port/0006-compiler-rt-add-the-C33-target.patch':
        lambda p: p.startswith('compiler-rt/'),
    'port/0007-libunwind-add-the-C33-FDPIC-target.patch':
        lambda p: p.startswith(('libunwind/', 'libcxxabi/')),
}

# lld/ELF/ScriptParser.cpp: the C33 output format belongs to the port, the
# OVERLAY fix to fixes/.  The intermediate text is pristine plus the first.
SPLIT = {
    'lld/ELF/ScriptParser.cpp': (
        'port/0003-lld-add-the-C33-target.patch',
        'fixes/0004-lld-OVERLAY-takes-an-AT-load-region.patch',
        ('      .Case("elf32-msp430", {ELF32LEKind, EM_MSP430})\n',
         '      .Case("elf32-msp430", {ELF32LEKind, EM_MSP430})\n'
         '      .Cases({"elf32-c33", "elf32-c33fdpic", "elf32-c33linux"},\n'
         '             {ELF32LEKind, EM_SE_C33})\n')),
}


def git(*args):
    return subprocess.run(['git', '-C', str(TREE), *args], capture_output=True,
                          text=True, check=True).stdout


def file_diff(a, b, path):
    with tempfile.TemporaryDirectory() as t:
        pa, pb = Path(t, 'a'), Path(t, 'b')
        pa.write_text(a)
        pb.write_text(b)
        r = subprocess.run(['diff', '-u', '--label', f'a/{path}', '--label',
                            f'b/{path}', str(pa), str(pb)], capture_output=True,
                           text=True)
    return f'diff --git a/{path} b/{path}\n' + r.stdout if r.stdout else ''


def header(patch):
    text = (HERE / 'patches' / patch).read_text()
    return text[:text.index('diff --git')]


for runtime in ('libcxx', 'libcxxabi', 'libunwind', 'runtimes'):
    if (TREE / runtime).exists() and not git('ls-tree', 'HEAD', runtime):
        sys.exit(f'HEAD is missing pristine {runtime}/. Use a baseline with the runtime sources.')

status = git('status', '--porcelain', '--untracked-files=all').splitlines()
added = sorted(l[3:] for l in status if l.startswith('??') and not l.endswith('.DS_Store'))
modified = sorted(l[3:] for l in status if l[:2].strip() == 'M')

files = HERE / 'files'
for f in added:
    dst = files / f
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes((TREE / f).read_bytes())
stale = [p for p in files.rglob('*') if p.is_file()
         and str(p.relative_to(files)) not in added]
for p in stale:
    print(f'warning: {p.relative_to(HERE)} is not in the tree any more')

bodies = {p: '' for p in list(PATCHES) + [s[1] for s in SPLIT.values()]}
for f in modified:
    if f in SPLIT:
        first, second, (old, new) = SPLIT[f]
        pristine = git('show', f'HEAD:{f}')
        current = (TREE / f).read_text()
        middle = pristine.replace(old, new, 1)
        bodies[first] += file_diff(pristine, middle, f)
        bodies[second] += file_diff(middle, current, f)
        continue
    owner = next((p for p, test in PATCHES.items() if test(f)), None)
    if owner is None:
        sys.exit(f'{f}: no patch owns it')
    bodies[owner] += file_diff(git('show', f'HEAD:{f}'), (TREE / f).read_text(), f)

for patch, body in bodies.items():
    (HERE / 'patches' / patch).write_text(header(patch) + body)
    print(f'{patch}: {sum(1 for l in body.splitlines() if l.startswith("+") and not l.startswith("+++"))} lines added')
print(f'files/: {len(added)} files')
