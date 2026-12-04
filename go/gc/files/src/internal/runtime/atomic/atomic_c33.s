// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "textflag.h"

// C33 Linux runs on one core. Mask interrupts across read-modify-write
// operations and restore the caller's PSR before writing the result slot.
#define ENTER MOVW PSR, R12; PSRCLR $4
#define LEAVE MOVW R12, PSR

// Address zero is mapped, so the memory access itself can't detect nil.
#define CHECKPTR \
	MOVW ptr+0(FP), R4; \
	CMP $0, R4; \
	BNE nonnull; \
	CALL ·panicNil(SB); \
nonnull:

#define CAS(name) \
TEXT name(SB), NOSPLIT, $0-13; \
	CHECKPTR; \
	MOVW old+4(FP), R5; \
	MOVW new+8(FP), R6; \
	MOVW $0, R8; \
	ENTER; \
	MOVW (R4), R7; \
	CMP R5, R7; \
	BNE done; \
	MOVW R6, (R4); \
	MOVW $1, R8; \
done: \
	LEAVE; \
	MOVB R8, ret+12(FP); \
	RET

CAS(·Cas)
CAS(·Casp1)
CAS(·Casint32)
CAS(·Casuintptr)
CAS(·CasRel)

#define LOAD(name, move, args) \
TEXT name(SB), NOSPLIT, $0-args; \
	CHECKPTR; \
	move (R4), R5; \
	move R5, ret+4(FP); \
	RET

#define STORE(name, move, args) \
TEXT name(SB), NOSPLIT, $0-args; \
	CHECKPTR; \
	move val+4(FP), R5; \
	move R5, (R4); \
	RET

LOAD(·Load, MOVW, 8)
LOAD(·Load8, MOVBU, 5)
LOAD(·LoadAcq, MOVW, 8)
LOAD(·LoadAcquintptr, MOVW, 8)
LOAD(·Loadp, MOVW, 8)
LOAD(·Loadint32, MOVW, 8)
LOAD(·Loaduint, MOVW, 8)
LOAD(·Loaduintptr, MOVW, 8)

STORE(·Store, MOVW, 8)
STORE(·Store8, MOVBU, 5)
STORE(·StoreRel, MOVW, 8)
STORE(·StoreReluintptr, MOVW, 8)
STORE(·StorepNoWB, MOVW, 8)
STORE(·Storeint32, MOVW, 8)
STORE(·Storeuintptr, MOVW, 8)

#define XADD(name) \
TEXT name(SB), NOSPLIT, $0-12; \
	CHECKPTR; \
	MOVW delta+4(FP), R5; \
	ENTER; \
	MOVW (R4), R6; \
	ADD R5, R6; \
	MOVW R6, (R4); \
	LEAVE; \
	MOVW R6, ret+8(FP); \
	RET

XADD(·Xadd)
XADD(·Xaddint32)
XADD(·Xadduintptr)

#define EXCHANGE(name, move, args) \
TEXT name(SB), NOSPLIT, $0-args; \
	CHECKPTR; \
	move new+4(FP), R5; \
	ENTER; \
	move (R4), R6; \
	move R5, (R4); \
	LEAVE; \
	move R6, ret+8(FP); \
	RET

EXCHANGE(·Xchg, MOVW, 12)
EXCHANGE(·Xchg8, MOVBU, 9)
EXCHANGE(·Xchgint32, MOVW, 12)
EXCHANGE(·Xchguintptr, MOVW, 12)

#define UPDATE(name, move, op, args) \
TEXT name(SB), NOSPLIT, $0-args; \
	CHECKPTR; \
	move val+4(FP), R5; \
	ENTER; \
	move (R4), R6; \
	op R6, R5; \
	move R5, (R4); \
	LEAVE; \
	RET

UPDATE(·And8, MOVBU, AND, 5)
UPDATE(·Or8, MOVBU, OR, 5)
UPDATE(·And, MOVW, AND, 8)
UPDATE(·Or, MOVW, OR, 8)

#define FETCH_UPDATE(name, op) \
TEXT name(SB), NOSPLIT, $0-12; \
	CHECKPTR; \
	MOVW val+4(FP), R5; \
	ENTER; \
	MOVW (R4), R6; \
	op R6, R5; \
	MOVW R5, (R4); \
	LEAVE; \
	MOVW R6, ret+8(FP); \
	RET

FETCH_UPDATE(·And32, AND)
FETCH_UPDATE(·Or32, OR)
FETCH_UPDATE(·Anduintptr, AND)
FETCH_UPDATE(·Oruintptr, OR)

// Go's 64-bit atomics on 32-bit targets require 8-byte alignment.
// Check it before entering the critical section.
#define CHECK64 \
	CHECKPTR; \
	MOVW R4, R9; \
	MOVW $7, R10; \
	AND R10, R9; \
	CMP $0, R9; \
	BEQ aligned; \
	CALL ·panicUnaligned(SB); \
aligned:

#define LOAD64(name) \
TEXT name(SB), NOSPLIT, $0-12; \
	CHECK64; \
	ENTER; \
	MOVW 0(R4), R5; \
	MOVW 4(R4), R6; \
	LEAVE; \
	MOVW R5, ret+4(FP); \
	MOVW R6, ret+8(FP); \
	RET

LOAD64(·Load64)
LOAD64(·Loadint64)

#define STORE64(name) \
TEXT name(SB), NOSPLIT, $0-12; \
	CHECK64; \
	MOVW val+4(FP), R5; \
	MOVW val+8(FP), R6; \
	ENTER; \
	MOVW R5, 0(R4); \
	MOVW R6, 4(R4); \
	LEAVE; \
	RET

STORE64(·Store64)
STORE64(·Storeint64)

#define CAS64(name) \
TEXT name(SB), NOSPLIT, $0-21; \
	CHECK64; \
	MOVW old+4(FP), R5; \
	MOVW old+8(FP), R6; \
	MOVW new+12(FP), R7; \
	MOVW new+16(FP), R8; \
	MOVW $0, R11; \
	ENTER; \
	MOVW 0(R4), R9; \
	MOVW 4(R4), R10; \
	CMP R5, R9; \
	BNE done; \
	CMP R6, R10; \
	BNE done; \
	MOVW R7, 0(R4); \
	MOVW R8, 4(R4); \
	MOVW $1, R11; \
done: \
	LEAVE; \
	MOVB R11, ret+20(FP); \
	RET

CAS64(·Cas64)
CAS64(·Casint64)

#define XADD64(name) \
TEXT name(SB), NOSPLIT, $0-20; \
	CHECK64; \
	MOVW delta+4(FP), R5; \
	MOVW delta+8(FP), R6; \
	ENTER; \
	MOVW 0(R4), R7; \
	MOVW 4(R4), R8; \
	ADD R5, R7; \
	ADC R6, R8; \
	MOVW R7, 0(R4); \
	MOVW R8, 4(R4); \
	LEAVE; \
	MOVW R7, ret+12(FP); \
	MOVW R8, ret+16(FP); \
	RET

XADD64(·Xadd64)
XADD64(·Xaddint64)

#define UPDATE64(name, update) \
TEXT name(SB), NOSPLIT, $0-20; \
	CHECK64; \
	MOVW val+4(FP), R5; \
	MOVW val+8(FP), R6; \
	ENTER; \
	MOVW 0(R4), R7; \
	MOVW 4(R4), R8; \
	update; \
	MOVW R5, 0(R4); \
	MOVW R6, 4(R4); \
	LEAVE; \
	MOVW R7, ret+12(FP); \
	MOVW R8, ret+16(FP); \
	RET

#define EXCHANGE64
#define AND64 AND R7, R5; AND R8, R6
#define OR64 OR R7, R5; OR R8, R6

UPDATE64(·Xchg64, EXCHANGE64)
UPDATE64(·Xchgint64, EXCHANGE64)
UPDATE64(·And64, AND64)
UPDATE64(·Or64, OR64)
