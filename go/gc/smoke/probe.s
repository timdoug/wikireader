#include "textflag.h"

TEXT ·TailIncrement(SB), NOSPLIT, $0-8
	JMP ·Increment(SB)

TEXT ·Increment(SB), NOSPLIT, $0-8
	MOVW value+0(FP), R4
	MOVW $1, R5
	ADD R5, R4
	MOVW R4, ret+4(FP)
	RET
