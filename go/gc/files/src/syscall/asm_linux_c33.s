// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "textflag.h"

TEXT ·rawSyscallNoError(SB), NOSPLIT, $0-24
	MOVW trap+0(FP), R4
	MOVW a1+4(FP), R6
	MOVW a2+8(FP), R7
	MOVW a3+12(FP), R8
	INT $0
	MOVW R4, r1+16(FP)
	MOVW $0, R5
	MOVW R5, r2+20(FP)
	RET

TEXT ·rawVforkSyscall(SB), NOSPLIT|NOFRAME, $0-24
	MOVW trap+0(FP), R4
	MOVW a1+4(FP), R6
	MOVW a2+8(FP), R7
	MOVW a3+12(FP), R8
	MOVW $0, R9
	MOVW $0, R10
	MOVW $0, R11
	// A vfork child can reuse the caller's stack before the parent
	// returns from the syscall. Keep this return address in a register.
	MOVW 0(SP), R12
	ADD $4, SP
	INT $0
	SUB $4, SP
	MOVW R12, 0(SP)
	MOVW $0xfffff001, R5
	CMP R5, R4
	BLTU vforkok
	MOVW $0, R5
	SUB R4, R5
	MOVW R5, err+20(FP)
	MOVW $-1, R4
	MOVW R4, r1+16(FP)
	RET
vforkok:
	MOVW R4, r1+16(FP)
	MOVW $0, R5
	MOVW R5, err+20(FP)
	RET
