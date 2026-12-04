// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "go_asm.h"
#include "textflag.h"
#include "funcdata.h"

// Restore the stack and context saved in a gobuf.
TEXT runtime·gogo(SB), NOSPLIT|NOFRAME, $0-4
	MOVW buf+0(FP), R4
	MOVW gobuf_g(R4), g
	MOVW gobuf_sp(R4), R5
	MOVW gobuf_pc(R4), R6
	MOVW gobuf_ctxt(R4), R11
	MOVW $0, R7
	MOVW R7, gobuf_sp(R4)
	MOVW R7, gobuf_ctxt(R4)
	MOVW R5, SP
	JMP R6

// The checked function's frame hasn't been allocated. Its return PC is
// one word above morestack's return PC.
TEXT runtime·morestack(SB), NOSPLIT|NOFRAME, $0-0
	MOVW g_m(g), R5
	MOVW 0(SP), R4
	MOVW R4, (g_sched+gobuf_pc)(g)
	MOVW $4(SP), R4
	MOVW R4, (g_sched+gobuf_sp)(g)
	MOVW R11, (g_sched+gobuf_ctxt)(g)

	MOVW m_g0(R5), R6
	CMP R6, g
	BNE checksignal
	CALL runtime·badmorestackg0(SB)
	CALL runtime·abort(SB)
checksignal:
	MOVW m_gsignal(R5), R7
	CMP R7, g
	BNE savecaller
	CALL runtime·badmorestackgsignal(SB)
	CALL runtime·abort(SB)
savecaller:
	MOVW 4(SP), R4
	MOVW R4, (m_morebuf+gobuf_pc)(R5)
	MOVW $8(SP), R4
	MOVW R4, (m_morebuf+gobuf_sp)(R5)
	MOVW g, (m_morebuf+gobuf_g)(R5)

	MOVW R6, g
	MOVW (g_sched+gobuf_sp)(g), R4
	MOVW R4, SP
	CALL runtime·newstack(SB)
	CALL runtime·abort(SB)
	RET

TEXT runtime·morestack_noctxt(SB), NOSPLIT|NOFRAME, $0-0
	MOVW $0, R11
	JMP runtime·morestack(SB)

TEXT runtime·mcall(SB), NOSPLIT|NOFRAME, $0-4
	MOVW fn+0(FP), R11
	MOVW g_m(g), R5
	MOVW m_g0(R5), R6
	CMP R6, g
	BNE switchm
	JMP runtime·badmcall(SB)
switchm:
	MOVW 0(SP), R4
	MOVW R4, (g_sched+gobuf_pc)(g)
	MOVW $4(SP), R4
	MOVW R4, (g_sched+gobuf_sp)(g)
	MOVW g, R7
	MOVW R6, g
	MOVW (g_sched+gobuf_sp)(g), R4
	MOVW R4, SP
	SUB $4, SP
	MOVW R7, 0(SP)
	MOVW (R11), R4
	CALL R4
	CALL runtime·badmcall2(SB)
	CALL runtime·abort(SB)
	RET

TEXT runtime·systemstack_switch(SB), NOSPLIT|NOFRAME, $0-0
	RET

TEXT runtime·systemstack(SB), NOSPLIT|NOFRAME, $0-4
	MOVW fn+0(FP), R11
	MOVW g_m(g), R5
	MOVW m_gsignal(R5), R6
	CMP R6, g
	BEQ noswitch
	MOVW m_g0(R5), R6
	CMP R6, g
	BEQ noswitch
	MOVW m_curg(R5), R7
	CMP R7, g
	BNE badsystem

	MOVW SP, R4
	MOVW R4, (g_sched+gobuf_sp)(g)
	MOVW $runtime·systemstack_switch(SB), R4
	MOVW R4, (g_sched+gobuf_pc)(g)
	MOVW R6, g
	MOVW (g_sched+gobuf_sp)(g), R4
	MOVW R4, SP
	MOVW (R11), R4
	CALL R4

	MOVW g_m(g), R5
	MOVW m_curg(R5), g
	MOVW (g_sched+gobuf_sp)(g), R4
	MOVW R4, SP
	MOVW $0, R4
	MOVW R4, (g_sched+gobuf_sp)(g)
	RET
noswitch:
	MOVW (R11), R4
	JMP R4
badsystem:
	MOVW $runtime·badsystemstack(SB), R4
	CALL R4
	CALL runtime·abort(SB)
	RET

TEXT runtime·mstart(SB), NOSPLIT|TOPFRAME, $0-0
	CALL runtime·mstart0(SB)
	RET

TEXT runtime·asminit(SB), NOSPLIT, $0-0
	RET

TEXT runtime·setg(SB), NOSPLIT, $0-4
	MOVW gg+0(FP), g
	RET

// C33 is single-core and orders stores. The call is a compiler barrier.
TEXT runtime·publicationBarrier(SB), NOSPLIT, $0-0
	RET

TEXT runtime·switchToCrashStack0(SB), NOSPLIT|NOFRAME, $0-4
	MOVW fn+0(FP), R11
	MOVW g_m(g), R5
	MOVW $runtime·gcrash(SB), g
	MOVW R5, g_m(g)
	MOVW g, m_g0(R5)
	MOVW (g_stack+stack_hi)(g), R4
	SUB $32, R4
	MOVW R4, SP
	MOVW (R11), R4
	CALL R4
	CALL runtime·abort(SB)
	RET

TEXT runtime·asmcgocall(SB), NOSPLIT|NOFRAME, $0-12
	MOVW fn+0(FP), R4
	MOVW arg+4(FP), R6
	MOVW SP, R7
	MOVW g, R8
	CMP $0, R8
	BEQ foreigncall
	MOVW g_m(g), R5
	MOVW m_gsignal(R5), R9
	CMP R9, g
	BEQ savedepth
	MOVW m_g0(R5), R9
	CMP R9, g
	BEQ savedepth
	MOVW R7, (g_sched+gobuf_sp)(g)
	MOVW $runtime·systemstack_switch(SB), R5
	MOVW R5, (g_sched+gobuf_pc)(g)
	MOVW R9, g
	MOVW (g_sched+gobuf_sp)(g), R5
	MOVW R5, SP
savedepth:
	// A callback can grow the Go stack, so remember the depth from its end.
	MOVW (g_stack+stack_hi)(R8), R5
	SUB R7, R5
	MOVW R5, R7
foreigncall:
	SUB $12, SP
	MOVW R8, 0(SP)
	MOVW R7, 4(SP)
	MOVW R15, 8(SP)
	MOVW 4(R4), R15
	MOVW (R4), R4
	CALL R4
	MOVW 8(SP), R15
	MOVW 0(SP), g
	MOVW 4(SP), R7
	CMP $0, g
	BEQ foreignreturn
	MOVW (g_stack+stack_hi)(g), R5
	SUB R7, R5
	MOVW R5, R7
foreignreturn:
	MOVW R7, SP
	MOVW R4, ret+8(FP)
	RET

TEXT runtime·goexit(SB), NOSPLIT|TOPFRAME, $0-0
	NOPHW
	CALL runtime·goexit1(SB)
	NOPHW

// The signal path can interpose this call at an arbitrary Go instruction.
TEXT runtime·asyncPreempt(SB), NOSPLIT, $76-0
	MOVW R0, 0(SP)
	MOVW R1, 4(SP)
	MOVW R2, 8(SP)
	MOVW R3, 12(SP)
	MOVW R4, 16(SP)
	MOVW R5, 20(SP)
	MOVW R6, 24(SP)
	MOVW R7, 28(SP)
	MOVW R8, 32(SP)
	MOVW R9, 36(SP)
	MOVW R10, 40(SP)
	MOVW R11, 44(SP)
	MOVW R12, 48(SP)
	MOVW g, 52(SP)
	MOVW R14, 56(SP)
	MOVW R15, 60(SP)
	MOVW PSR, R4
	MOVW R4, 64(SP)
	MOVW ALR, R4
	MOVW R4, 68(SP)
	MOVW AHR, R4
	MOVW R4, 72(SP)
	CALL runtime·asyncPreempt2(SB)

	MOVW 72(SP), R4
	MOVW R4, AHR
	MOVW 68(SP), R4
	MOVW R4, ALR
	MOVW 64(SP), R4
	MOVW R4, PSR
	MOVW 60(SP), R15
	MOVW 56(SP), R14
	MOVW 52(SP), g
	MOVW 48(SP), R12
	MOVW 44(SP), R11
	MOVW 40(SP), R10
	MOVW 36(SP), R9
	MOVW 32(SP), R8
	MOVW 28(SP), R7
	MOVW 24(SP), R6
	MOVW 20(SP), R5
	MOVW 16(SP), R4
	MOVW 12(SP), R3
	MOVW 8(SP), R2
	MOVW 4(SP), R1
	MOVW 0(SP), R0
	RET

// R9 holds the byte count on entry and the reserved buffer address on
// return. Preserve all other registers used by the Go register allocator.
TEXT gcWriteBarrier<>(SB), NOSPLIT, $28-0
	NO_LOCAL_POINTERS
retry:
	MOVW g_m(g), R10
	MOVW m_p(R10), R10
	MOVW (p_wbBuf+wbBuf_next)(R10), R12
	MOVW (p_wbBuf+wbBuf_end)(R10), R14
	ADD R12, R9
	CMP R14, R9
	BLEU havebuffer

	SUB R12, R9
	MOVW R4, 0(SP)
	MOVW R5, 4(SP)
	MOVW R6, 8(SP)
	MOVW R7, 12(SP)
	MOVW R8, 16(SP)
	MOVW R9, 20(SP)
	MOVW R11, 24(SP)
	CALL runtime·wbBufFlush(SB)
	MOVW 0(SP), R4
	MOVW 4(SP), R5
	MOVW 8(SP), R6
	MOVW 12(SP), R7
	MOVW 16(SP), R8
	MOVW 20(SP), R9
	MOVW 24(SP), R11
	JMP retry
havebuffer:
	MOVW R9, (p_wbBuf+wbBuf_next)(R10)
	MOVW R12, R9
	RET

#define WBBUF(name, size) \
TEXT name<ABIInternal>(SB), NOSPLIT|NOFRAME, $0-0; \
	MOVW $size, R9; \
	JMP gcWriteBarrier<>(SB)

WBBUF(runtime·gcWriteBarrier1, 4)
WBBUF(runtime·gcWriteBarrier2, 8)
WBBUF(runtime·gcWriteBarrier3, 12)
WBBUF(runtime·gcWriteBarrier4, 16)
WBBUF(runtime·gcWriteBarrier5, 20)
WBBUF(runtime·gcWriteBarrier6, 24)
WBBUF(runtime·gcWriteBarrier7, 28)
WBBUF(runtime·gcWriteBarrier8, 32)
