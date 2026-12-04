// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33 && !purego

#include "textflag.h"

TEXT ·shiftInBit(SB), NOSPLIT, $0-52
	MOVW x_base+0(FP), R0
	MOVW d_base+12(FP), R1
	MOVW modulus_base+24(FP), R2
	MOVW modulus_len+28(FP), R3
	MOVW mask+36(FP), R4
	MOVW bit+40(FP), R5
	SLL $2, R3
	ADD R2, R3
	CMP R3, R2
	BEQ done
	CMP R2, R2	// Start the borrow chain at zero.
limb:
	// Select the previous result with the mask, then shift in one bit.
	MOVW (R0), R8
	MOVW (R1), R9
	XOR R8, R9
	AND R4, R9
	XOR R8, R9
	MOVW R9, R8
	SLL $1, R9
	OR R5, R9
	MOVW R8, R5
	SRL $31, R5
	MOVWP R9, (R0)

	MOVWP (R2), R8
	SBC R8, R9
	MOVWP R9, (R1)

	// Test the public loop bound with XOR to preserve the borrow flag.
	MOVW R2, R8
	XOR R3, R8
	BNE limb
done:
	MOVW $0, R7
	ADC R7, R7
	MOVW R5, carry+44(FP)
	MOVW R7, borrow+48(FP)
	RET
