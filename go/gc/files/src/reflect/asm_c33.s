// Copyright 2012 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build c33

#include "textflag.h"
#include "funcdata.h"

// The result-valid flag lives after the four outgoing arguments.
#define STUB(NAME, TARGET) \
TEXT NAME(SB), NOSPLIT|WRAPPER, $20; \
	NO_LOCAL_POINTERS; \
	MOVW R11, 0(SP); \
	MOVW $argframe+0(FP), R4; \
	MOVW R4, 4(SP); \
	MOVW $16(SP), R4; \
	MOVW R4, 8(SP); \
	MOVW $0, R5; \
	MOVW R5, 12(SP); \
	MOVW R5, 16(SP); \
	CALL TARGET(SB); \
	RET

STUB(·makeFuncStub, ·callReflect)
STUB(·methodValueCall, ·callMethod)
