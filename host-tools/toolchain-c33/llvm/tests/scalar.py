#!/usr/bin/env python3
"""Check C33 scalar operand allocation and filled delay slots with llc."""
from pathlib import Path
import re
import subprocess
import sys

bin_dir = (Path(sys.argv[1]) if len(sys.argv) > 1 else
           Path(__file__).resolve().parents[2] / 'work/llvm-build/bin')
source = """
extern unsigned combine(unsigned, unsigned, unsigned);
float madd(float x, float a, float b) { return x * a + b; }
double dadd(double a, double b) { return a + b; }
void accumulate(double *restrict x, const double *restrict y, int n) {
    for (int i = 0; i < n; ++i)
        x[i] += y[i];
}
extern double opaque(void);
double preserve(double a, double b) {
    double x = a + b;
    return x * opaque();
}
#ifdef __c33mmu__
void scratch(void) { __asm__ volatile ("" ::: "d8", "s9", "v10", "d11"); }
double ninth(double a, float b, double c, float d, double e, float f,
             double g, float h, double i) { return i + h + g; }
#endif
unsigned quotient(unsigned x, unsigned y) { return x / y; }
unsigned both(unsigned x, unsigned y, unsigned *r) {
    *r = x % y;
    return x / y;
}
unsigned choose(unsigned x, unsigned y) {
    if (x > y)
        return combine(x, y, y - 4) + x;
    return combine(y, x, x + 5);
}
"""


def body(name):
    match = re.search(rf'^{name}:(.*?)^\.Lfunc_end', assembly, re.M | re.S)
    if not match:
        sys.exit(f'{target}: missing {name}')
    return re.findall(r'^\s*([a-z][\w.]*)\b', match[1], re.M)


for core in ('c33', 'c33mmu'):
    for abi in ('unknown-elf', 'unknown-linux-musl'):
        target = f'{core}-{abi}'
        ir = subprocess.check_output([bin_dir / 'clang', f'--target={target}',
                                      '-O2', '-ffp-contract=off', '-emit-llvm',
                                      '-S', '-o', '-', '-x', 'c', '-'], input=source, text=True)
        assembly = subprocess.check_output([bin_dir / 'llc', '-O2', '-verify-machineinstrs',
                                            '-o', '-'], input=ir, text=True)
        fp, div, both = (body(f) for f in ('madd', 'quotient', 'both'))
        if core == 'c33':
            if re.search(r'%(?:s|d|v)\d+|divremu\.w', assembly):
                sys.exit(f'{target}: unexpected extended instruction')
        elif (fp.count('fadd.s') != 1 or fp.count('fmul.s') != 1 or
              'fmov.s' in fp or len(fp) > 3 or
              div.count('divremu.w') != 1 or len(div) > 3 or
              both.count('divremu.w') != 1 or len(both) > 5):
            sys.exit(f'{target}: unexpected arithmetic sequence\n{assembly}')
        elif (body('dadd').count('fadd.d') != 1 or
              len(body('dadd')) != 2 or
              body('accumulate').count('vld.d') != 2 or
              body('accumulate').count('vst.d') != 1 or
              'fmov.s' in body('accumulate') or
              body('ninth').count('vld.d') != 1 or
              body('preserve').count('vst.q') != 1 or
              body('preserve').count('vld.q') != 1 or
              body('scratch').count('vst.q') != 4 or
              body('scratch').count('vld.q') != 4):
            sys.exit(f'{target}: unexpected double or loop code\n{assembly}')
        print(f'{target}: scalar instructions and delay slots passed')

# The kernel's compiler-rt forwards two i128 arguments to __udivmodti4.
# A merged vector copy would clobber userspace state. An i128 copy would
# introduce an illegal type after legalization.
forward = """
typedef unsigned __int128 wide;
extern wide divide(wide, wide, wide *);
wide quotient128(wide x, wide y) { return divide(x, y, 0); }
typedef unsigned long long pair __attribute__((aligned(8)));
pair exchange(pair *p, pair x) { return __atomic_exchange_n(p, x, 5); }
pair inline_pair(pair x) {
    __asm__ ("add %R0,%0" : "+r"(x));
    return x;
}
"""
ir = subprocess.check_output([bin_dir / 'clang', '--target=c33mmu-unknown-elf',
                              '-O2', '-Xclang', '-no-implicit-float', '-emit-llvm',
                              '-S', '-o', '-', '-x', 'c', '-'], input=forward, text=True)
assembly = subprocess.check_output([bin_dir / 'llc', '-O2', '-verify-machineinstrs',
                                    '-o', '-'], input=ir, text=True)
if re.search(r'%[sdv]\d+', assembly) or not {'ll.d', 'sc.d'} <= set(body('exchange')):
    sys.exit(f'unexpected kernel register or atomic sequence\n{assembly}')
print('c33mmu-unknown-elf: i128 argument copy and integer pairs passed')
