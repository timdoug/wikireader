// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33 && !purego

#include "textflag.h"

TEXT ·addMulVVW1024(SB), NOSPLIT, $0-16
	MOVW $32, R7
	JMP addMulVVWBody<>(SB)

TEXT ·addMulVVW1536(SB), NOSPLIT, $0-16
	MOVW $48, R7
	JMP addMulVVWBody<>(SB)

TEXT ·addMulVVW2048(SB), NOSPLIT, $0-16
	MOVW $64, R7
	JMP addMulVVWBody<>(SB)

// Accumulate x[i]*y + z[i] + carry in two words. The high word becomes
// the next limb's carry.
#define ADD_MUL_LIMB(carry, high) \
	MOVWP (R5), R9; \
	MLTUW R6, R9; \
	MOVW (R4), R12; \
	MOVW ALR, R9; \
	MOVW AHR, high; \
	ADD carry, R9; \
	ADC R10, high; \
	ADD R12, R9; \
	ADC R10, high; \
	MOVWP R9, (R4)

// The public limb count in R7 is a multiple of four. Alternating the carry
// between R8 and R11 lets each limb use the previous high word directly.
TEXT addMulVVWBody<>(SB), NOSPLIT, $0-16
	MOVW z+0(FP), R4
	MOVW x+4(FP), R5
	MOVW y+8(FP), R6
	MOVW $0, R8
	MOVW $0, R10
limb:
	ADD_MUL_LIMB(R8, R11)
	ADD_MUL_LIMB(R11, R8)
	ADD_MUL_LIMB(R8, R11)
	ADD_MUL_LIMB(R11, R8)
	SUB $4, R7
	BNE limb
	MOVW R8, c+12(FP)
	RET
