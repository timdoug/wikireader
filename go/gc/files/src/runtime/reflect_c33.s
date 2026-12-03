// Copyright 2012 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build c33

#include "textflag.h"
#include "funcdata.h"

// Match a frame size to a wrapper whose fixed stack frame can hold it.
#define DISPATCH(NAME, SIZE) \
	MOVW $SIZE, R5; \
	CMP R4, R5; \
	BLTU 3(PC); \
	MOVW $NAME(SB), R5; \
	JMP R5

TEXT ·reflectcall(SB), NOSPLIT|NOFRAME, $0-28
	MOVW frameSize+20(FP), R4
	DISPATCH(runtime·call16, 16)
	DISPATCH(runtime·call32, 32)
	DISPATCH(runtime·call64, 64)
	DISPATCH(runtime·call128, 128)
	DISPATCH(runtime·call256, 256)
	DISPATCH(runtime·call512, 512)
	DISPATCH(runtime·call1024, 1024)
	DISPATCH(runtime·call2048, 2048)
	DISPATCH(runtime·call4096, 4096)
	DISPATCH(runtime·call8192, 8192)
	DISPATCH(runtime·call16384, 16384)
	DISPATCH(runtime·call32768, 32768)
	DISPATCH(runtime·call65536, 65536)
	DISPATCH(runtime·call131072, 131072)
	DISPATCH(runtime·call262144, 262144)
	DISPATCH(runtime·call524288, 524288)
	DISPATCH(runtime·call1048576, 1048576)
	DISPATCH(runtime·call2097152, 2097152)
	DISPATCH(runtime·call4194304, 4194304)
	DISPATCH(runtime·call8388608, 8388608)
	DISPATCH(runtime·call16777216, 16777216)
	DISPATCH(runtime·call33554432, 33554432)
	DISPATCH(runtime·call67108864, 67108864)
	DISPATCH(runtime·call134217728, 134217728)
	DISPATCH(runtime·call268435456, 268435456)
	DISPATCH(runtime·call536870912, 536870912)
	DISPATCH(runtime·call1073741824, 1073741824)
	JMP runtime·badreflectcall(SB)

#define CALLFN(NAME, SIZE) \
TEXT NAME(SB), WRAPPER, $SIZE-28; \
	NO_LOCAL_POINTERS; \
	MOVW $stackArgsType+0(FP), R9; \
	MOVW 8(R9), R4; \
	MOVW 12(R9), R6; \
	MOVW SP, R5; \
	CMP $0, R6; \
	BEQ copydone; \
copyargs: \
	MOVB (R4), R7; \
	MOVB R7, (R5); \
	ADD $1, R4; \
	ADD $1, R5; \
	SUB $1, R6; \
	CMP $0, R6; \
	BNE copyargs; \
copydone: \
	MOVW 4(R9), R11; \
	MOVW (R11), R4; \
	PCDATA $PCDATA_StackMapIndex, $0; \
	CALL R4; \
	MOVW $stackArgsType+0(FP), R9; \
	MOVW 0(R9), R4; \
	MOVW 8(R9), R5; \
	MOVW 12(R9), R7; \
	MOVW 16(R9), R8; \
	MOVW SP, R6; \
	ADD R8, R5; \
	ADD R8, R6; \
	SUB R8, R7; \
	CALL callRet<>(SB); \
	RET

// Use a separate frame so the arguments fit even in the smallest wrapper.
TEXT callRet<>(SB), NOSPLIT, $20-0
	MOVW R4, 0(SP)
	MOVW R5, 4(SP)
	MOVW R6, 8(SP)
	MOVW R7, 12(SP)
	MOVW $0, R4
	MOVW R4, 16(SP)
	CALL runtime·reflectcallmove(SB)
	RET

CALLFN(·call16, 16)
CALLFN(·call32, 32)
CALLFN(·call64, 64)
CALLFN(·call128, 128)
CALLFN(·call256, 256)
CALLFN(·call512, 512)
CALLFN(·call1024, 1024)
CALLFN(·call2048, 2048)
CALLFN(·call4096, 4096)
CALLFN(·call8192, 8192)
CALLFN(·call16384, 16384)
CALLFN(·call32768, 32768)
CALLFN(·call65536, 65536)
CALLFN(·call131072, 131072)
CALLFN(·call262144, 262144)
CALLFN(·call524288, 524288)
CALLFN(·call1048576, 1048576)
CALLFN(·call2097152, 2097152)
CALLFN(·call4194304, 4194304)
CALLFN(·call8388608, 8388608)
CALLFN(·call16777216, 16777216)
CALLFN(·call33554432, 33554432)
CALLFN(·call67108864, 67108864)
CALLFN(·call134217728, 134217728)
CALLFN(·call268435456, 268435456)
CALLFN(·call536870912, 536870912)
CALLFN(·call1073741824, 1073741824)
