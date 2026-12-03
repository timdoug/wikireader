//go:build c33

#include "textflag.h"

TEXT runtime·memclrNoHeapPointers(SB), NOSPLIT, $0-8
	MOVW ptr+0(FP), R4
	MOVW n+4(FP), R5
	CMP $0, R5
	BEQ cleardone
	MOVW $0, R6
	MOVW R4, R7
	OR R5, R7
	MOVW $3, R8
	AND R8, R7
	BNE clearbytes
clearwords:
	MOVW R6, (R4)
	ADD $4, R4
	SUB $4, R5
	BNE clearwords
	JMP cleardone
clearbytes:
	MOVB R6, (R4)
	ADD $1, R4
	SUB $1, R5
	BNE clearbytes
cleardone:
	RET

// When the addresses and length are word-aligned, move whole words so
// the garbage collector can't observe a partially copied pointer.
#define COPYLOOP(label, move, step, width) \
label: \
	move (R5), R8; \
	move R8, (R4); \
	step $width, R5; \
	step $width, R4; \
	SUB $width, R6; \
	BNE label; \
	RET

TEXT runtime·memmove(SB), NOSPLIT, $0-12
	MOVW to+0(FP), R4
	MOVW from+4(FP), R5
	MOVW n+8(FP), R6
	CMP $0, R6
	BEQ movedone
	MOVW R4, R7
	OR R5, R7
	OR R6, R7
	MOVW $3, R8
	AND R8, R7
	CMP R5, R4
	BEQ movedone
	BLTU moveforward
	ADD R6, R4
	ADD R6, R5
	CMP $0, R7
	BNE backbytes
	SUB $4, R4
	SUB $4, R5
	COPYLOOP(backwords, MOVW, SUB, 4)
backbytes:
	SUB $1, R4
	SUB $1, R5
	COPYLOOP(backone, MOVBU, SUB, 1)
moveforward:
	CMP $0, R7
	BNE forwardbytes
	COPYLOOP(forwardwords, MOVW, ADD, 4)
	COPYLOOP(forwardbytes, MOVBU, ADD, 1)
movedone:
	RET

TEXT runtime·memequal(SB), NOSPLIT, $0-13
	MOVW a+0(FP), R4
	MOVW b+4(FP), R5
	MOVW size+8(FP), R6
	MOVW $ret+12(FP), R7
	JMP memeqbody<>(SB)

TEXT runtime·memequal_varlen(SB), NOSPLIT, $0-9
	MOVW a+0(FP), R4
	MOVW b+4(FP), R5
	MOVW 4(R11), R6
	MOVW $ret+8(FP), R7
	JMP memeqbody<>(SB)

TEXT memeqbody<>(SB), NOSPLIT, $0-0
	CMP R5, R4
	BEQ equal
	CMP $0, R6
	BEQ equal
compare:
	MOVBU (R4), R8
	MOVBU (R5), R9
	CMP R9, R8
	BNE unequal
	ADD $1, R4
	ADD $1, R5
	SUB $1, R6
	BNE compare
equal:
	MOVW $1, R8
	MOVB R8, (R7)
	RET
unequal:
	MOVW $0, R8
	MOVB R8, (R7)
	RET
