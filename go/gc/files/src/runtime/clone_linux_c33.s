// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "go_asm.h"
#include "textflag.h"

TEXT runtime·clone(SB), NOSPLIT|NOFRAME, $0-24
	MOVW flags+0(FP), R6
	MOVW stk+4(FP), R7
	MOVW mp+8(FP), R5
	MOVW gp+12(FP), R14
	MOVW fn+16(FP), R12
	MOVW $0, R8
	MOVW $0, R9
	MOVW $0, R10
	MOVW $220, R4 // clone
	INT $0
	CMP $0, R4
	BEQ child
	MOVW R4, ret+20(FP)
	RET

child:
	// The kernel copies registers across clone but installs a new SP.
	// Mark this transition in the function's unwind metadata.
	MOVW SP, R8
	MOVW R8, SP
	MOVW R14, g
	CMP $0, R5
	BEQ run
	CMP $0, R14
	BEQ run
	MOVW R5, g_m(g)
	MOVW $178, R4 // gettid
	INT $0
	MOVW R4, m_procid(R5)
	MOVW $0, R4
	MOVW R4, (m_procid+4)(R5)
run:
	CALL R12
	MOVW $0, R6
	MOVW $93, R4 // exit the thread
	INT $0
childfault:
	INT $3
	JMP childfault
