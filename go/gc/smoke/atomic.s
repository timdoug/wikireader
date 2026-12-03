#include "textflag.h"

// The smoke executable doesn't link runtime.panic. Exit so the test can
// observe that the Go atomic primitive rejected an unaligned pointer.
TEXT ·panicUnaligned(SB), NOSPLIT, $0-0
	MOVW $93, R4
	MOVW $91, R6
	INT $0
	RET

TEXT ·panicNil(SB), NOSPLIT, $0-0
	MOVW $93, R4
	MOVW $92, R6
	INT $0
	RET
