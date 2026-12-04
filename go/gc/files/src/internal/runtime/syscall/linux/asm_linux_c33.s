// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "textflag.h"

// func Syscall6(num, a1, a2, a3, a4, a5, a6 uintptr) (r1, r2, errno uintptr)
TEXT ·Syscall6(SB), NOSPLIT, $0-40
	MOVW num+0(FP), R4
	MOVW a1+4(FP), R6
	MOVW a2+8(FP), R7
	MOVW a3+12(FP), R8
	MOVW a4+16(FP), R9
	MOVW a5+20(FP), R10
	MOVW a6+24(FP), R11
	INT $0
	MOVW $0, R6
	MOVW R6, r2+32(FP)
	// Linux encodes errno as the top 4095 word values.
	MOVW $0xfffff001, R5
	CMP R5, R4
	BLTU ok
	SUB R4, R6
	MOVW R6, errno+36(FP)
	MOVW $-1, R4
	MOVW R4, r1+28(FP)
	RET
ok:
	MOVW R4, r1+28(FP)
	MOVW R6, errno+36(FP)
	RET
