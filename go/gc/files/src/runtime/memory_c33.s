// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33

#include "textflag.h"

TEXT runtime·memclrNoHeapPointers(SB), NOSPLIT, $0-8
	MOVW ptr+0(FP), R4
	MOVW n+4(FP), R5
	CMP $0, R5
	BEQ cleardone
	MOVW $0, R6
	MOVW $3, R8
clearalign:
	MOVW R4, R7
	AND R8, R7
	BEQ clearblocks
	MOVBUP R6, (R4)
	SUB $1, R5
	BNE clearalign
	RET
clearblocks:
	MOVW R5, R7
	SRL $4, R7
	CMP $0, R7
	BEQ clearwords
	MOVW $15, R8
	AND R8, R5
clearblock:
	MOVWP R6, (R4)
	MOVWP R6, (R4)
	MOVWP R6, (R4)
	MOVWP R6, (R4)
	SUB $1, R7
	BNE clearblock
clearwords:
	CMP $4, R5
	BLTU cleartail
	MOVWP R6, (R4)
	SUB $4, R5
	JMP clearwords
cleartail:
	CMP $0, R5
	BEQ cleardone
clearbytes:
	MOVBUP R6, (R4)
	SUB $1, R5
	BNE clearbytes
cleardone:
	RET

// Use whole-word stores for aligned pointers so the garbage collector
// can't observe a partially copied pointer.
#define COPYBACK(label, move, width) \
label: \
	move (R5), R8; \
	move R8, (R4); \
	SUB $width, R5; \
	SUB $width, R4; \
	SUB $width, R6; \
	BNE label; \
	RET

#define COPYFORWARD(move) \
	move (R5), R8; \
	move R8, (R4)

TEXT runtime·memmove(SB), NOSPLIT, $0-12
	MOVW to+0(FP), R4
	MOVW from+4(FP), R5
	MOVW n+8(FP), R6
	CMP $0, R6
	BEQ movedone
	CMP R5, R4
	BEQ movedone
	BLTU moveforward
	MOVW R4, R7
	SUB R5, R7
	CMP R6, R7
	BLTU moveback
moveforward:
	MOVW R4, R7
	XOR R5, R7
	MOVW $3, R9
	AND R9, R7
	BNE forwardbyteblocks
forwardalign:
	MOVW R4, R7
	AND R9, R7
	BEQ forwardwordblocks
	COPYFORWARD(MOVBUP)
	SUB $1, R6
	BNE forwardalign
	RET
forwardwordblocks:
	MOVW R6, R7
	SRL $4, R7
	CMP $0, R7
	BEQ forwardwords
	MOVW $15, R9
	AND R9, R6
forwardwordblock:
	COPYFORWARD(MOVWP)
	COPYFORWARD(MOVWP)
	COPYFORWARD(MOVWP)
	COPYFORWARD(MOVWP)
	SUB $1, R7
	BNE forwardwordblock
forwardwords:
	CMP $4, R6
	BLTU forwardtail
	COPYFORWARD(MOVWP)
	SUB $4, R6
	JMP forwardwords
forwardbyteblocks:
	MOVW R6, R7
	SRL $2, R7
	CMP $0, R7
	BEQ forwardtail
	AND R9, R6
forwardbyteblock:
	COPYFORWARD(MOVBUP)
	COPYFORWARD(MOVBUP)
	COPYFORWARD(MOVBUP)
	COPYFORWARD(MOVBUP)
	SUB $1, R7
	BNE forwardbyteblock
forwardtail:
	CMP $0, R6
	BEQ movedone
forwardbytes:
	COPYFORWARD(MOVBUP)
	SUB $1, R6
	BNE forwardbytes
	RET
moveback:
	MOVW R4, R7
	OR R5, R7
	OR R6, R7
	MOVW $3, R8
	AND R8, R7
	ADD R6, R4
	ADD R6, R5
	CMP $0, R7
	BNE backbytes
	SUB $4, R4
	SUB $4, R5
	COPYBACK(backwords, MOVW, 4)
backbytes:
	SUB $1, R4
	SUB $1, R5
	COPYBACK(backone, MOVBU, 1)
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
