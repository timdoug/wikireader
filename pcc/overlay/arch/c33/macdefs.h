/*
 * Copyright (c) 2026 The WikiReader project.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Machine-dependent defines for both passes: the Seiko Epson C33 (S1C33)
 * running FDPIC Linux, with the calling convention of GCC's c33-linux-musl
 * (host-tools/toolchain-c33/gcc/ABI.md in the WikiReader tree).
 */

#define makecc(val,i)	lastcon = (lastcon<<8)|((val<<24)>>24);

/*
 * The frame pointer is virtual: FPREG names the stack pointer as it was on
 * entry, the address of the return address, and local2.c rewrites every
 * reference to it into one from %sp. Incoming stack arguments start one
 * word above it.
 */
#define ARGINIT		32	/* # bits above fp where arguments start */
#define AUTOINIT	0	/* # bits below fp where automatics start */

#define SZCHAR		8
#define SZBOOL		8
#define SZSHORT		16
#define SZINT		32
#define SZLONG		32
#define SZPOINT(t)	32
#define SZLONGLONG	64
#define SZFLOAT		32
#define SZDOUBLE	64
#define SZLDOUBLE	64

/* Nothing is aligned beyond a word (GCC's BIGGEST_ALIGNMENT is 32). */
#define ALCHAR		8
#define ALBOOL		8
#define ALSHORT		16
#define ALINT		32
#define ALLONG		32
#define ALPOINT		32
#define ALLONGLONG	32
#define ALFLOAT		32
#define ALDOUBLE	32
#define ALLDOUBLE	32
#define ALSTACK		32
#define ALMAX		32

#define MIN_CHAR	-128
#define MAX_CHAR	127
#define MAX_UCHAR	255
#define MIN_SHORT	-32768
#define MAX_SHORT	32767
#define MAX_USHORT	65535
#define MIN_INT		(-0x7fffffff-1)
#define MAX_INT		0x7fffffff
#define MAX_UNSIGNED	0xffffffffU
#define MIN_LONG	MIN_INT
#define MAX_LONG	MAX_INT
#define MAX_ULONG	MAX_UNSIGNED
#define MIN_LONGLONG	0x8000000000000000LL
#define MAX_LONGLONG	0x7fffffffffffffffLL
#define MAX_ULONGLONG	0xffffffffffffffffULL

#undef	CHAR_UNSIGNED
#define BOOL_TYPE	UCHAR

typedef long long CONSZ;
typedef unsigned long long U_CONSZ;
typedef long long OFFSZ;

#define CONFMT	"%lld"
#define LABFMT	".L%d"
#define STABLBL	".LL%d"

#define STACK_DOWN
#undef	FIELDOPS
#define TARGET_ENDIAN TARGET_LE
#define TARGET_FLT_EVAL_METHOD	0

#define BYTEOFF(x)	((x)&03)
#define wdal(k)		(BYTEOFF(k)==0)

#define STOARG(p)
#define STOFARG(p)
#define STOSTARG(p)
#define genfcall(a,b)	gencall(a,b)

#define szty(t)	(((t) == DOUBLE || (t) == LDOUBLE || \
	(t) == LONGLONG || (t) == ULONGLONG) ? 2 : 1)

/*
 * Registers.  %r0-%r3 are preserved across calls, %r4-%r14 are not; %r4
 * (%r4:%r5) returns values and %r6-%r9 carry arguments.  %r15 holds the
 * module's data pointer and is never allocated.
 */
#define R0	0
#define R1	1
#define R2	2
#define R3	3
#define R4	4
#define R5	5
#define R6	6
#define R7	7
#define R8	8
#define R9	9
#define R10	10
#define R11	11
#define R12	12
#define R13	13
#define R14	14
#define R15	15
#define SP	16	/* the real stack pointer */
#define FP	17	/* the virtual frame pointer */

/* Register pairs, low word in the first register. */
#define R0R1	18
#define R1R2	19
#define R2R3	20
#define R4R5	21
#define R5R6	22
#define R6R7	23
#define R7R8	24
#define R8R9	25
#define R9R10	26
#define R10R11	27
#define R11R12	28
#define R12R13	29
#define R13R14	30

#define MAXREGS	31
#define NUMCLASS 2

#define RSTATUS \
	SAREG|PERMREG, SAREG|PERMREG, SAREG|PERMREG, SAREG|PERMREG,	\
	SAREG|TEMPREG, SAREG|TEMPREG, SAREG|TEMPREG, SAREG|TEMPREG,	\
	SAREG|TEMPREG, SAREG|TEMPREG, SAREG|TEMPREG, SAREG|TEMPREG,	\
	SAREG|TEMPREG, SAREG|TEMPREG, SAREG|TEMPREG, 0, 0, 0,		\
	0, 0, 0,	/* pairs of preserved registers are never allocated */ \
	SBREG|TEMPREG, SBREG|TEMPREG, SBREG|TEMPREG, SBREG|TEMPREG,	\
	SBREG|TEMPREG, SBREG|TEMPREG, SBREG|TEMPREG, SBREG|TEMPREG,	\
	SBREG|TEMPREG, SBREG|TEMPREG,

#define ROVERLAP \
	{ R0R1, -1 },					\
	{ R0R1, R1R2, -1 },				\
	{ R1R2, R2R3, -1 },				\
	{ R2R3, -1 },					\
	{ R4R5, -1 },					\
	{ R4R5, R5R6, -1 },				\
	{ R5R6, R6R7, -1 },				\
	{ R6R7, R7R8, -1 },				\
	{ R7R8, R8R9, -1 },				\
	{ R8R9, R9R10, -1 },				\
	{ R9R10, R10R11, -1 },				\
	{ R10R11, R11R12, -1 },				\
	{ R11R12, R12R13, -1 },				\
	{ R12R13, R13R14, -1 },				\
	{ R13R14, -1 },					\
	{ -1 },						\
	{ -1 },						\
	{ -1 },						\
	{ R0, R1, R1R2, -1 },				\
	{ R1, R2, R0R1, R2R3, -1 },			\
	{ R2, R3, R1R2, -1 },				\
	{ R4, R5, R5R6, -1 },				\
	{ R5, R6, R4R5, R6R7, -1 },			\
	{ R6, R7, R5R6, R7R8, -1 },			\
	{ R7, R8, R6R7, R8R9, -1 },			\
	{ R8, R9, R7R8, R9R10, -1 },			\
	{ R9, R10, R8R9, R10R11, -1 },			\
	{ R10, R11, R9R10, R11R12, -1 },		\
	{ R11, R12, R10R11, R12R13, -1 },		\
	{ R12, R13, R11R12, R13R14, -1 },		\
	{ R13, R14, R12R13, -1 },

/* The low and high registers of a pair. */
#define PAIRLO(r)	((r) < R4R5 ? (r) - R0R1 : (r) - R4R5 + R4)
#define PAIRHI(r)	(PAIRLO(r) + 1)

#define FPREG	FP
#define STKREG	SP

#define PCLASS(p)	(1 << gclass((p)->n_type))
#define GCLASS(x)	((x) < R0R1 ? CLASSA : CLASSB)
#define DECRA(x,y)	(((x) >> (y*6)) & 63)
#define ENCRD(x)	(x)
#define ENCRA1(x)	((x) << 6)
#define ENCRA2(x)	((x) << 12)
#define ENCRA(x,y)	((x) << (6+y*6))
#define RETREG(x)	retreg(x)

int COLORMAP(int c, int *r);
int retreg(int ty);
int features(int f);

/*
 * Special shapes. The values keep clear of the bits of the ordinary
 * shapes and register classes, which findops() tests a special shape for.
 */
#define SNCON	(SPECIAL|(1<<20))	/* unnamed constant */
#define SCON6	(SPECIAL|(2<<20))	/* unnamed constant in sign6 */
#define SDP	(SPECIAL|(3<<20))	/* %r15 */
#define SDOFF	(SPECIAL|(4<<20))	/* named constant: data offset from __dp */
#define SFUNC	(SPECIAL|(5<<20))	/* named constant: a function, for a call */
#define SFRAME	(SPECIAL|(6<<20))	/* the frame pointer or %sp */

/*
 * How pass 1 classifies a named constant for pass 2 (local2.c):
 * the address of a function defined static in this file, of another
 * function, of data defined in this file, and of anything else.
 */
#define ATTR_MI_TARGET	ATTR_C33_SYM, ATTR_C33_STRET
#define C33_LOCALFN	1
#define C33_EXTFN	2
#define C33_LOCALDATA	3
#define C33_OTHER	4

#define COM	"\t; "
#define NARGREGS	4

/* va_arg rounds every argument to a word. */
#define MYVAARGSZ	SZINT

#define USE_IEEEFP_32
#define FLT_PREFIX	IEEEFP_32
#define USE_IEEEFP_64
#define DBL_PREFIX	IEEEFP_64
#define LDBL_PREFIX	IEEEFP_64
#define DEFAULT_FPI_DEFS { &fpi_binary32, &fpi_binary64, &fpi_binary64 }

#define HAVE_WEAKREF
#define HASP2ALIGN		/* .align takes a power of two */
#define ALFTN		16	/* functions are halfword-aligned */
