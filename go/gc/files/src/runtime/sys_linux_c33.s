// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

#include "textflag.h"

// The C33 Linux kernel gets the syscall number in R4 and arguments in R6–R11.
#define SYS_openat 56
#define SYS_close 57
#define SYS_pipe2 59
#define SYS_read 63
#define SYS_write 64
#define SYS_exit 93
#define SYS_exit_group 94
#define SYS_setitimer 103
#define SYS_timer_create 107
#define SYS_timer_delete 111
#define SYS_sched_getaffinity 123
#define SYS_sched_yield 124
#define SYS_kill 129
#define SYS_tgkill 131
#define SYS_sigaltstack 132
#define SYS_rt_sigprocmask 135
#define SYS_getpid 172
#define SYS_gettid 178
#define SYS_brk 214
#define SYS_munmap 215
#define SYS_mmap2 222
#define SYS_mincore 232
#define SYS_madvise 233
#define SYS_clock_gettime64 403
#define SYS_clock_nanosleep_time64 407
#define SYS_timer_settime64 409
#define SYS_futex_time64 422

TEXT runtime·exit(SB), NOSPLIT, $0-4
	MOVW code+0(FP), R6
	MOVW $SYS_exit_group, R4
	INT $0
	CALL runtime·abort(SB)
	RET

TEXT runtime·exitThread(SB), NOSPLIT, $0-4
	MOVW wait+0(FP), R5
	MOVW $0, R6
	MOVW $SYS_exit, R4
	// The caller can reclaim our stack as soon as this store completes.
	MOVW R6, (R5)
	INT $0
exitfault:
	INT $3
	JMP exitfault

TEXT runtime·abort(SB), NOSPLIT, $0-0
abortloop:
	INT $3
	JMP abortloop

TEXT runtime·breakpoint(SB), NOSPLIT, $0-0
	INT $3
	RET

TEXT runtime·open(SB), NOSPLIT, $0-16
	MOVW $-100, R6 // AT_FDCWD
	MOVW name+0(FP), R7
	MOVW mode+4(FP), R8
	MOVW perm+8(FP), R9
	MOVW $SYS_openat, R4
	INT $0
	// Return -1 for Linux syscall errors, as required by runtime.open.
	MOVW $0xfffff001, R5
	CMP R5, R4
	BLTU openok
	MOVW $-1, R4
openok:
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·closefd(SB), NOSPLIT, $0-8
	MOVW fd+0(FP), R6
	MOVW $SYS_close, R4
	INT $0
	// Return -1 for Linux syscall errors, as required by runtime.closefd.
	MOVW $0xfffff001, R5
	CMP R5, R4
	BLTU closeok
	MOVW $-1, R4
closeok:
	MOVW R4, ret+4(FP)
	RET

// func pipe2(flags int32) (r, w, errno int32)
TEXT runtime·pipe2(SB), NOSPLIT, $0-16
	MOVW $r+4(FP), R6
	MOVW flags+0(FP), R7
	MOVW $SYS_pipe2, R4
	INT $0
	MOVW R4, errno+12(FP)
	RET

TEXT runtime·read(SB), NOSPLIT, $0-16
	MOVW fd+0(FP), R6
	MOVW p+4(FP), R7
	MOVW n+8(FP), R8
	MOVW $SYS_read, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·write1(SB), NOSPLIT, $0-16
	MOVW fd+0(FP), R6
	MOVW p+4(FP), R7
	MOVW n+8(FP), R8
	MOVW $SYS_write, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·getpid(SB), NOSPLIT, $0-4
	MOVW $SYS_getpid, R4
	INT $0
	MOVW R4, ret+0(FP)
	RET

TEXT runtime·gettid(SB), NOSPLIT, $0-4
	MOVW $SYS_gettid, R4
	INT $0
	MOVW R4, ret+0(FP)
	RET

TEXT runtime·tgkill(SB), NOSPLIT, $0-12
	MOVW tgid+0(FP), R6
	MOVW tid+4(FP), R7
	MOVW sig+8(FP), R8
	MOVW $SYS_tgkill, R4
	INT $0
	RET

TEXT runtime·raise(SB), NOSPLIT, $0-4
	MOVW $SYS_getpid, R4
	INT $0
	MOVW R4, R6
	MOVW $SYS_gettid, R4
	INT $0
	MOVW R4, R7
	MOVW sig+0(FP), R8
	MOVW $SYS_tgkill, R4
	INT $0
	RET

TEXT runtime·raiseproc(SB), NOSPLIT, $0-4
	MOVW $SYS_getpid, R4
	INT $0
	MOVW R4, R6
	MOVW sig+0(FP), R7
	MOVW $SYS_kill, R4
	INT $0
	RET

TEXT runtime·sbrk0(SB), NOSPLIT, $0-4
	MOVW $0, R6
	MOVW $SYS_brk, R4
	INT $0
	MOVW R4, ret+0(FP)
	RET

TEXT runtime·osyield(SB), NOSPLIT, $0-0
	MOVW $SYS_sched_yield, R4
	INT $0
	RET

TEXT runtime·procyieldAsm(SB), NOSPLIT, $0-4
	MOVW cycles+0(FP), R4
	CMP $0, R4
	BEQ yielded
yieldspin:
	NOPHW
	SUB $1, R4
	BNE yieldspin
yielded:
	RET

TEXT runtime·usleep(SB), NOSPLIT, $16-4
	MOVW usec+0(FP), R5
	MOVW $1000000, R4
	MOVW $0, R6
seconds:
	CMP R4, R5
	BLTU nanos
	SUB R4, R5
	ADD $1, R6
	JMP seconds
nanos:
	MOVW R6, 0(SP)
	MOVW $0, R7
	MOVW R7, 4(SP)
	MOVW R7, 12(SP)
	MOVW $1000, R4
	MLTUW R4, R5
	MOVW ALR, R5
	MOVW R5, 8(SP)
	MOVW $1, R6 // CLOCK_MONOTONIC
	MOVW SP, R8
	MOVW $0, R9
	MOVW $SYS_clock_nanosleep_time64, R4
	INT $0
	RET

TEXT runtime·setitimer(SB), NOSPLIT, $0-12
	MOVW mode+0(FP), R6
	MOVW new+4(FP), R7
	MOVW old+8(FP), R8
	MOVW $SYS_setitimer, R4
	INT $0
	RET

TEXT runtime·timer_create(SB), NOSPLIT, $0-16
	MOVW clockid+0(FP), R6
	MOVW sevp+4(FP), R7
	MOVW timerid+8(FP), R8
	MOVW $SYS_timer_create, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·timer_settime(SB), NOSPLIT, $0-20
	MOVW timerid+0(FP), R6
	MOVW flags+4(FP), R7
	MOVW new+8(FP), R8
	MOVW old+12(FP), R9
	MOVW $SYS_timer_settime64, R4
	INT $0
	MOVW R4, ret+16(FP)
	RET

TEXT runtime·timer_delete(SB), NOSPLIT, $0-8
	MOVW timerid+0(FP), R6
	MOVW $SYS_timer_delete, R4
	INT $0
	MOVW R4, ret+4(FP)
	RET

TEXT runtime·sched_getaffinity(SB), NOSPLIT, $0-16
	MOVW pid+0(FP), R6
	MOVW len+4(FP), R7
	MOVW buf+8(FP), R8
	MOVW $SYS_sched_getaffinity, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·mmap(SB), NOSPLIT, $0-32
	MOVW addr+0(FP), R6
	MOVW n+4(FP), R7
	MOVW prot+8(FP), R8
	MOVW flags+12(FP), R9
	MOVW fd+16(FP), R10
	MOVW off+20(FP), R11
	SRL $12, R11 // mmap2 uses 4096-byte units.
	MOVW $SYS_mmap2, R4
	INT $0
	MOVW $0, R6
	MOVW $0xfffff001, R5
	CMP R5, R4
	BLTU mapok
	MOVW R6, p+24(FP)
	SUB R4, R6
	MOVW R6, err+28(FP)
	RET
mapok:
	MOVW R4, p+24(FP)
	MOVW R6, err+28(FP)
	RET

TEXT runtime·munmap(SB), NOSPLIT, $0-8
	MOVW addr+0(FP), R6
	MOVW n+4(FP), R7
	MOVW $SYS_munmap, R4
	INT $0
	CMP $0, R4
	BEQ unmapok
	CALL runtime·abort(SB)
unmapok:
	RET

TEXT runtime·madvise(SB), NOSPLIT, $0-16
	MOVW addr+0(FP), R6
	MOVW n+4(FP), R7
	MOVW flags+8(FP), R8
	MOVW $SYS_madvise, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·mincore(SB), NOSPLIT, $0-16
	MOVW addr+0(FP), R6
	MOVW n+4(FP), R7
	MOVW dst+8(FP), R8
	MOVW $SYS_mincore, R4
	INT $0
	MOVW R4, ret+12(FP)
	RET

TEXT runtime·rtsigprocmask(SB), NOSPLIT, $0-16
	MOVW how+0(FP), R6
	MOVW new+4(FP), R7
	MOVW old+8(FP), R8
	MOVW size+12(FP), R9
	MOVW $SYS_rt_sigprocmask, R4
	INT $0
	CMP $0, R4
	BEQ sigmaskok
	CALL runtime·abort(SB)
sigmaskok:
	RET

TEXT runtime·sigaltstack(SB), NOSPLIT, $0-8
	MOVW new+0(FP), R6
	MOVW old+4(FP), R7
	MOVW $SYS_sigaltstack, R4
	INT $0
	CMP $0, R4
	BEQ altstackok
	CALL runtime·abort(SB)
altstackok:
	RET

TEXT runtime·futex(SB), NOSPLIT, $0-28
	MOVW addr+0(FP), R6
	MOVW op+4(FP), R7
	MOVW val+8(FP), R8
	MOVW ts+12(FP), R9
	MOVW addr2+16(FP), R10
	MOVW val3+20(FP), R11
	MOVW $SYS_futex_time64, R4
	INT $0
	MOVW R4, ret+24(FP)
	RET

TEXT runtime·walltime(SB), NOSPLIT, $16-12
	MOVW $0, R6 // CLOCK_REALTIME
	MOVW SP, R7
	MOVW $SYS_clock_gettime64, R4
	INT $0
	CMP $0, R4
	BEQ wallok
	CALL runtime·abort(SB)
wallok:
	MOVW 0(SP), R4
	MOVW 4(SP), R5
	MOVW 8(SP), R6
	MOVW R4, sec+0(FP)
	MOVW R5, sec+4(FP)
	MOVW R6, nsec+8(FP)
	RET

TEXT runtime·nanotime1(SB), NOSPLIT, $16-8
	MOVW $1, R6 // CLOCK_MONOTONIC
	MOVW SP, R7
	MOVW $SYS_clock_gettime64, R4
	INT $0
	CMP $0, R4
	BEQ nanook
	CALL runtime·abort(SB)
nanook:
	MOVW $1000000000, R4
	MOVW 0(SP), R5
	MLTUW R4, R5
	MOVW ALR, R6
	MOVW AHR, R7
	MOVW 4(SP), R5
	MLTUW R4, R5
	MOVW ALR, R8
	ADD R8, R7
	MOVW 8(SP), R5
	MOVW $0, R8
	ADD R5, R6
	ADC R8, R7
	MOVW R6, ret+0(FP)
	MOVW R7, ret+4(FP)
	RET

TEXT runtime·cputicks(SB), NOSPLIT, $0-8
	JMP runtime·nanotime1(SB)
