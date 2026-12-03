#include "textflag.h"

TEXT ·StackProbe(SB), 0, $8212-8
	MOVW arg+0(FP), R4
	MOVW R4, 0(SP)
	MOVW 0(SP), R4
	MOVW R4, ret+4(FP)
	RET

// Observe the slow path without attempting to grow the C harness's stack.
TEXT runtime·morestack_noctxt(SB), NOSPLIT, $0-0
	MOVW $93, R4
	MOVW $94, R6
	INT $0
	RET
