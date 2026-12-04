// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "textflag.h"

GLOBL runtime·sigtrampFDPIC(SB), NOPTR, $8

TEXT runtime·sigtramp(SB), NOSPLIT|TOPFRAME, $12-0
	MOVW R6, 0(SP)
	MOVW R7, 4(SP)
	MOVW R8, 8(SP)
	CALL runtime·sigtrampgo(SB)
	RET

TEXT runtime·cgoSigtramp(SB), NOSPLIT|NOFRAME, $0-0
	JMP runtime·sigtramp(SB)

// Pass the kernel a descriptor for the Go signal handler. Preserve
// descriptors returned for handlers installed by other code.
TEXT runtime·rt_sigaction(SB), NOSPLIT, $16-20
	MOVW sig+0(FP), R6
	MOVW new+4(FP), R7
	MOVW old+8(FP), R8
	MOVW size+12(FP), R9
	MOVW $runtime·sigtrampFDPIC(SB), R11
	MOVW $runtime·sigtramp(SB), R12
	CMP $0, R7
	BEQ install
	MOVW (R7), R4
	CMP R12, R4
	BEQ descriptor
	MOVW $runtime·cgoSigtramp(SB), R5
	CMP R5, R4
	BNE install
descriptor:
	MOVW R11, 0(SP)
	MOVW 4(R7), R4
	MOVW R4, 4(SP)
	MOVW 8(R7), R4
	MOVW R4, 8(SP)
	MOVW 12(R7), R4
	MOVW R4, 12(SP)
	MOVW SP, R7
install:
	MOVW $134, R4 // rt_sigaction
	INT $0
	MOVW R4, ret+16(FP)
	CMP $0, R4
	BNE sigdone
	CMP $0, R8
	BEQ sigdone
	MOVW (R8), R5
	CMP R11, R5
	BNE sigdone
	MOVW R12, (R8)
sigdone:
	RET

TEXT runtime·sigfwd(SB), NOSPLIT, $8-16
	MOVW R15, 0(SP)
	MOVW g, 4(SP)
	MOVW fn+0(FP), R5
	MOVW sig+4(FP), R6
	MOVW info+8(FP), R7
	MOVW ctx+12(FP), R8
	MOVW 0(R5), R4
	MOVW 4(R5), R15
	CALL R4
	MOVW 0(SP), R15
	MOVW 4(SP), g
	RET
