// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "go_asm.h"
#include "textflag.h"

// musl's FDPIC startup relocates the image and establishes R15 before
// calling main with argc and argv in R6 and R7.
TEXT main(SB), NOSPLIT|TOPFRAME, $16-0
	MOVW R6, 8(SP)
	MOVW R7, 12(SP)
	MOVW $runtime·g0(SB), g
	MOVW $runtime·m0(SB), R4
	MOVW g, m_g0(R4)
	MOVW R4, g_m(g)

	MOVW SP, R5
	MOVW R5, (g_stack+stack_hi)(g)
	SUB $(64*1024), R5
	MOVW R5, (g_stack+stack_lo)(g)
	ADD $const_stackGuard, R5
	MOVW R5, g_stackguard0(g)
	MOVW R5, g_stackguard1(g)

	MOVW $runtime·sigtrampFDPIC(SB), R4
	MOVW $runtime·sigtramp(SB), R5
	MOVW R5, 0(R4)
	MOVW R15, 4(R4)

	CALL runtime·check(SB)
	MOVW 8(SP), R6
	MOVW 12(SP), R7
	MOVW R6, 0(SP)
	MOVW R7, 4(SP)
	CALL runtime·args(SB)
	CALL runtime·osinit(SB)
	CALL runtime·schedinit(SB)

	MOVW $runtime·mainPC(SB), R4
	MOVW R4, 0(SP)
	CALL runtime·newproc(SB)
	CALL runtime·mstart(SB)
	CALL runtime·abort(SB)
	RET

DATA runtime·mainPC(SB)/4, $runtime·main(SB)
GLOBL runtime·mainPC(SB), RODATA, $4
