#!/usr/bin/env python3
"""Write a random program of vector instructions for mmu_lockstep.cpp.

    vector_test.py SEED [COUNT] > program.S

The program mixes SIMD and scalar FP with integer code.
It exercises loads and stores at any address, accesses across lines and
into faulting pages, and undefined encodings. The registers are stored to
memory at intervals, where the harness compares both models.
"""
import random
import struct
import sys

rng = random.Random(int(sys.argv[1]))
count = int(sys.argv[2]) if len(sys.argv) > 2 else 2500

THREE = ([*range(0, 3), *range(4, 7), *range(8, 11), *range(12, 15), *range(16, 19),
          *range(20, 23), *range(24, 45), 64, 65, 66, 68, 69, 72, 73, 74, 76, 77])
WIDE = 0x81201000           # PG_DATA through the megapage of RAM
SPLIT = 0x40018000          # PG_SPLIT, seven pages
base = {}
recent = [0, 1, 2, 3]


def reg():
    # Registers written a moment ago are likely operands.
    return rng.choice(recent[-4:]) if rng.random() < .6 else rng.randrange(16)


def dest():
    recent.append(rng.randrange(16))
    return recent[-1]


def emit(group, p, a, d):
    if rng.random() < .1:
        print("\tnop")      # move the pair across the fetch words
    print(f"\t.short\t{0xc000 | p:#06x}, {0xf000 | group << 8 | a << 4 | d:#06x}")


def operation():
    kind = rng.choices((0, 1, 2, 3), (12, 3, 2, 3))[0]
    if kind == 0:
        op = rng.choice(THREE)
        emit(0, op << 4 | (0 if op in (76, 77) else reg()), reg(), dest())
    elif kind == 1:
        emit(1, rng.randrange(3) << 8 | reg() << 4 | reg(), reg(), dest())
    elif kind == 2:
        op = rng.randrange(6)
        emit(2, op << 5 | rng.randrange(32 if op & 1 else 16), reg(), dest())
    else:
        op = rng.randrange(7)
        lane = rng.randrange(4) if 3 <= op <= 5 else 0
        source = rng.randrange(8, 12) if op in (0, 1, 2, 4) else reg()
        emit(3, op << 4 | lane, source, rng.randrange(8, 12) if op > 4 else dest())


def scalar_fp():
    op = rng.choice([*range(0xe0, 0xee), *range(0xf4, 0xf8), *range(0xfb, 0xff)])
    src = rng.randrange(8, 12) if op in (0xe6, 0xe8, 0xe9, 0xfb) else reg()
    dst = rng.randrange(8, 12) if op in (0xe7, 0xea, 0xeb, 0xfc) else (
        reg() if op in (0xe4, 0xe5) else dest())
    print(f"\t.short\t{op << 8 | src << 4 | dst:#06x}")


def point(r, address):
    print(f"\txld.w\t%r{r},{address:#x}")
    base[r] = address


def memory():
    group = rng.choice((8, 8, 8, 9, 10, 12, 12, 12, 13, 14, 11, 15))
    d = reg() if group >= 12 else dest()
    if group & 3 == 3:
        emit(group, rng.randrange(200), rng.randrange(3), d)
        return
    r = rng.randrange(4, 8)
    if r not in base or rng.random() < .3:
        point(r, WIDE + rng.randrange(0x400, 0xc00))
    low, high = WIDE, WIDE + 0x1000 - 64
    step = rng.choice((16, 8, 4, -16, rng.randrange(-40, 40)))
    if not low + 64 < base[r] + step < high:
        point(r, WIDE + 0x800)
    after = rng.random() < .5
    emit(group, (0x1000 if after else 0) | step & 0xfff, r, d)
    if after:
        base[r] += step


def fault():
    # The last bytes of a page: RAM, RAM, a hole, RAM, a read-only page,
    # a page outside RAM, RAM.
    r = rng.randrange(4, 8)
    group = rng.choice((8, 9, 10, 12, 13, 14))
    print(f"\txld.w\t%r{r},{SPLIT + rng.randrange(1, 7) * 0x1000 - rng.randrange(-2, 18):#x}")
    base.pop(r, None)
    emit(group, rng.choice((0, 0x1010)), r, reg() if group >= 12 else dest())


def undefined():
    group, p = rng.randrange(8), rng.randrange(0x2000)
    if group == 3 and p < 0x70:
        group = 5
    emit(group, p, rng.randrange(16), 8)


def integer():
    r = rng.randrange(8, 12)
    other = rng.randrange(8, 12)
    print("\t" + rng.choice((
        f"add\t%r{r},%r{other}", f"xor\t%r{r},%r{other}", f"sll\t%r{r},{rng.randrange(1, 8)}",
        f"xld.w\t%r3,{WIDE + 4 * rng.randrange(1024):#x}\n\tld.w\t%r{r},[%r3]",
        f"xld.w\t%r3,{WIDE + 4 * rng.randrange(1024):#x}\n\tld.w\t[%r3],%r{r}",
        f"ld.w\t%r{r},%psr", f"ld.w\t%r{r},{rng.randrange(-32, 32)}")))


def dump():
    print(f"\txld.w\t%r7,{WIDE + 0x1010:#x}")
    base.pop(7, None)
    for i in range(16):
        emit(12, 0x1010, 7, i)


print("""#include "mmu_test.h"
	.section .test,"ax"
	.global	_start
_start:
	xld.w	%r4,KSTACK
	ld.w	%sp,%r4
	ld.w	%r4,0
	xld.w	%r5,next
	ld.w	%r6,0
1:	ld.w	[%r4]+,%r5
	add	%r6,1
	cmp	%r6,16
	jrne	1b
	ld.w	%r4,12
	xld.w	%r5,undefined
	ld.w	[%r4]+,%r5
	xld.w	%r5,page
	ld.w	[%r4]+,%r5
	xld.w	%r5,enable
	ld.w	[%r4]+,%r5
	ld.w	%r4,0
	ld.w	%ttbr,%r4
	xld.w	%r4,ROOT1 + 1
	ld.w	%ptbr,%r4
	tlbi.all
	ld.w	%r4,1
	ld.w	%mmucr,%r4
	xld.w	%r4,0x81204800
	ld.w	%sp,%r4
	xld.w	%r4,data
	xld.w	%r5,0x81201000
	xld.w	%r6,1024
1:	ld.w	%r7,[%r4]+
	ld.w	[%r5]+,%r7
	sub	%r6,1
	jrne	1b
	jp	begin

	/* Skip the halfword of an access outside RAM. */
next:	ld.w	%r12,[%sp+1]
	add	%r12,2
	ld.w	[%sp+1],%r12
	reti
	/* Skip the prefix and the halfword of a page fault. */
page:	ld.w	%r13,%far
	ld.w	%r14,%fsr
	ld.w	%r12,[%sp+1]
	add	%r12,4
	ld.w	[%sp+1],%r12
undefined:
	reti
	/* The first vector instruction, or one after VE was cleared. */
enable:	ld.w	%r13,%far
	ld.w	%r14,%fsr
	ld.w	%r12,[%sp]
	xoor	%r12,0x2000
	ld.w	[%sp],%r12
	reti

begin:
	/* First use in a call slot faults before the return address is pushed.
	   Retry with VE enabled and return through another FP slot. */
	xld.w	%r8,7
	call.d	1f
	itof.d	%d15,%r8
	jp	2f
1:	ret.d
	fadd.d	%d15,%d15
2:	ftoi.d	%r8,%d15""")
# Fill the registers from memory before the first operation.
point(4, WIDE)
for i in range(16):
    emit(8, 0x1010, 4, i)
base.pop(4)
# Keep these dependencies adjacent. A load feeds both multiplier inputs,
# the product feeds the byte selector, and a binary32 result supplies the
# third operand while an independent load uses the same write port. Then
# overwrite a pending binary32 destination with a split load.
print("""
	vld.q	%v0,[%r4]
	vmuln.b	%v1,%v0,%v0
	valign	%v2,%v1,%v0,5
	vitof.s	%v3,%v2
	vld.q	%v4,[%r4+16]
	vsel	%v5,%v2,%v4,%v3
	vst.q	[%r4+48],%v5
	vfadd.s	%v6,%v3,%v3
	vld.q	%v6,[%r4+7]
	vziph.h	%v7,%v0,%v6
	vst.q	[%r4+64],%v7
	vst.q	[%r4+80],%v6

	/* The scalar and packed ALUs share lane 0. Chain their results
	   through vector moves, narrow stack transfers and both source ports. */
	vfadd.s	%v9,%v3,%v3
	fadd.s	%s9,%s9
	fmov.s	%s5,%s9
	fcvt.d.s %d5,%s5
	vst.d	[%sp+3],%v5
	vld.d	%v7,[%sp+3]
	fadd.d	%d7,%d5
	fmov.d	%d11,%d7
	fcvt.s.d %s11,%d11
	vst.w	[%sp+13],%v11
	vld.w	%v13,[%sp+13]
	vfsub.s	%v15,%v13,%v11
	fmov.s	%r8,%s15
	fmov.s	%s1,%r8
	vst.q	[%r4+96],%v1
	vst.q	[%r4+112],%v5
	vst.q	[%r4+128],%v11

	/* The crossbar reads integer operands only in the low word.
	   Exercise its most distant outputs and the scalar clear masks. */
	xld.w	%r12,0x76543210
	vdup.w	%v0,%r12
	vdup.h	%v1,%r12
	vdup.b	%v2,%r12
	vins.w	%v2,3,%r12
	fmov.d	%d3,%d0
	fmov.s	%s4,%s1
	vst.q	[%r4+144],%v0
	vst.q	[%r4+160],%v1
	vst.q	[%r4+176],%v2
	vst.q	[%r4+192],%v3
	vst.q	[%r4+208],%v4""")
for i in range(count):
    rng.choices((operation, scalar_fp, memory, fault, undefined, integer, dump),
                (45, 17, 25, 2, 1, 15, 1))[0]()
    if rng.random() < .004:
        print("\tld.w\t%r12,%psr\n\txand\t%r12,0x1fff\n\tld.w\t%psr,%r12")
dump()
print("""	xld.w	%r10,0x600dc0de
	xld.w	%r11,FINISH
	ld.w	[%r11],%r10
1:	jp	1b
	.balign	16
data:""")
FLOATS = (0, 0x80000000, 1, 0x7f800000, 0xff800000, 0x7fc00001, 0x7f7fffff, 0x3f800000,
          0x4b000000, 0x4f000000, 0xcf000000, 0x00800000, 0x3f000000, 0xffffffff, 0x7fffffff)
for i in range(1024):
    kind = rng.randrange(4)
    v = rng.getrandbits(32) if kind < 2 else rng.choice(FLOATS) if kind == 2 else \
        struct.unpack("<I", struct.pack("<f", rng.uniform(-1e5, 1e5)))[0]
    print(f"\t.long\t{v:#x}")
