/*
 * Copyright (c) 2026 The WikiReader project.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Instruction table for the C33. Operations are two-operand, destination
 * first: "add %rd,%rs" is rd += rs. Memory operands are a register plus an
 * unsigned displacement; the x- forms take any displacement or immediate,
 * and gas drops the ext prefixes a small one does not need. A register
 * holding a char or short holds it sign- or zero-extended to a word.
 * Templates that touch memory start with ZP, which prints the ext prefixes
 * of an operand off %r15 (local2.c).
 */

#include "pass2.h"

#define TUWORD	TUNSIGNED|TULONG
#define TSWORD	TINT|TLONG
#define TWORD	TUWORD|TSWORD
#define TW	TWORD|TPOINT|TFLOAT	/* a word in one register */
#define TLL	TLONGLONG|TULONGLONG
#define TBIG	TLL|TDOUBLE|TLDOUBLE	/* a register pair */
#define TSMALL	TCHAR|TUCHAR|TSHORT|TUSHORT

#define NAREG	NEEDS(NREG(A, 1))
#define NBREG	NEEDS(NREG(B, 1))
#define XSL(c)	NEEDS(NREG(c, 1), NSL(c))

struct optab table[] = {
/* First entry must be an empty entry */
{ -1, FOREFF, SANY, TANY, SANY, TANY, 0, 0, "", },

{ PCONV,	INAREG,
	SAREG,	TW,
	SAREG,	TW,
		0,	RLEFT,
		"", },

/*
 * Conversions. A register already holds a narrower value extended to a
 * word, so widening within a word is free.
 */
{ SCONV,	INAREG,
	SAREG,	TW|TSMALL,
	SAREG,	TW,
		0,	RLEFT,
		"", },

{ SCONV,	INAREG,
	SAREG,	TW|TSHORT|TUSHORT|TUCHAR,
	SAREG,	TCHAR,
		XSL(A),	RESC1,
		"\tld.b A1,AL\n", },

{ SCONV,	INAREG,
	SAREG,	TW|TSHORT|TUSHORT|TCHAR,
	SAREG,	TUCHAR,
		XSL(A),	RESC1,
		"\tld.ub A1,AL\n", },

{ SCONV,	INAREG,
	SAREG,	TCHAR|TUCHAR,
	SAREG,	TSHORT,
		0,	RLEFT,
		"", },

{ SCONV,	INAREG,
	SAREG,	TW|TUSHORT,
	SAREG,	TSHORT,
		XSL(A),	RESC1,
		"\tld.h A1,AL\n", },

{ SCONV,	INAREG,
	SAREG,	TUCHAR,
	SAREG,	TUSHORT,
		0,	RLEFT,
		"", },

{ SCONV,	INAREG,
	SAREG,	TW|TSHORT|TCHAR,
	SAREG,	TUSHORT,
		XSL(A),	RESC1,
		"\tld.uh A1,AL\n", },

/* Narrow loads straight from memory. */
{ SCONV,	INAREG,
	SOREG,	TCHAR,
	SAREG,	TW|TSHORT,
		NAREG,	RESC1,
		"\tZPxld.b A1,AL\n", },

{ SCONV,	INAREG,
	SOREG,	TUCHAR,
	SAREG,	TW|TSHORT|TUSHORT,
		NAREG,	RESC1,
		"\tZPxld.ub A1,AL\n", },

{ SCONV,	INAREG,
	SOREG,	TSHORT,
	SAREG,	TW,
		NAREG,	RESC1,
		"\tZPxld.h A1,AL\n", },

{ SCONV,	INAREG,
	SOREG,	TUSHORT,
	SAREG,	TW,
		NAREG,	RESC1,
		"\tZPxld.uh A1,AL\n", },

/* To 64 bits. */
{ SCONV,	INBREG,
	SAREG,	TSWORD|TCHAR|TSHORT,
	SBREG,	TLL,
		NBREG,	RESC1,
		"\tld.w A1,AL\n\tld.w U1,AL\n\txsra U1,31\n", },

{ SCONV,	INBREG,
	SAREG,	TUWORD|TPOINT|TUCHAR|TUSHORT,
	SBREG,	TLL,
		NBREG,	RESC1,
		"\tld.w A1,AL\n\tld.w U1,0\n", },

{ SCONV,	INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"", },

/* From 64 bits. */
{ SCONV,	INAREG,
	SBREG,	TLL,
	SAREG,	TW,
		NAREG,	RESC1,
		"\tld.w A1,AL\n", },

{ SCONV,	INAREG,
	SBREG,	TLL,
	SAREG,	TCHAR,
		NAREG,	RESC1,
		"\tld.b A1,AL\n", },

{ SCONV,	INAREG,
	SBREG,	TLL,
	SAREG,	TUCHAR,
		NAREG,	RESC1,
		"\tld.ub A1,AL\n", },

{ SCONV,	INAREG,
	SBREG,	TLL,
	SAREG,	TSHORT,
		NAREG,	RESC1,
		"\tld.h A1,AL\n", },

{ SCONV,	INAREG,
	SBREG,	TLL,
	SAREG,	TUSHORT,
		NAREG,	RESC1,
		"\tld.uh A1,AL\n", },

/*
 * Calls. ZF prints a direct target, ZC restores %r15 when the callee may
 * be in another module and stores a structure result returned in
 * registers. An indirect call goes through the descriptor.
 */
{ CALL,		FOREFF,
	SFUNC,	TANY,
	SANY,	TANY,
		0,	0,
		"\tscall ZF\nZC", },

{ UCALL,	FOREFF,
	SFUNC,	TANY,
	SANY,	TANY,
		0,	0,
		"\tscall ZF\nZC", },

{ CALL,		INAREG,
	SFUNC,	TANY,
	SAREG,	TANY,
		XSL(A),	RESC1,
		"\tscall ZF\nZC", },

{ UCALL,	INAREG,
	SFUNC,	TANY,
	SAREG,	TANY,
		XSL(A),	RESC1,
		"\tscall ZF\nZC", },

{ CALL,		INBREG,
	SFUNC,	TANY,
	SBREG,	TANY,
		XSL(B),	RESC1,
		"\tscall ZF\nZC", },

{ UCALL,	INBREG,
	SFUNC,	TANY,
	SBREG,	TANY,
		XSL(B),	RESC1,
		"\tscall ZF\nZC", },

{ STCALL,	FOREFF,
	SFUNC,	TANY,
	SANY,	TANY,
		XSL(A),	0,
		"\tscall ZF\nZC", },

{ USTCALL,	FOREFF,
	SFUNC,	TANY,
	SANY,	TANY,
		XSL(A),	0,
		"\tscall ZF\nZC", },

{ STCALL,	INAREG,
	SFUNC,	TANY,
	SANY,	TANY,
		XSL(A),	RESC1,
		"\tscall ZF\nZC", },

{ USTCALL,	INAREG,
	SFUNC,	TANY,
	SANY,	TANY,
		XSL(A),	RESC1,
		"\tscall ZF\nZC", },

{ CALL,		FOREFF,
	SAREG,	TANY,
	SANY,	TANY,
		0,	0,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ UCALL,	FOREFF,
	SAREG,	TANY,
	SANY,	TANY,
		0,	0,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ CALL,		INAREG,
	SAREG,	TANY,
	SAREG,	TANY,
		XSL(A),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ UCALL,	INAREG,
	SAREG,	TANY,
	SAREG,	TANY,
		XSL(A),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ CALL,		INBREG,
	SAREG,	TANY,
	SBREG,	TANY,
		XSL(B),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ UCALL,	INBREG,
	SAREG,	TANY,
	SBREG,	TANY,
		XSL(B),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ STCALL,	FOREFF,
	SAREG,	TANY,
	SANY,	TANY,
		XSL(A),	0,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ USTCALL,	FOREFF,
	SAREG,	TANY,
	SANY,	TANY,
		XSL(A),	0,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ STCALL,	INAREG,
	SAREG,	TANY,
	SANY,	TANY,
		XSL(A),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

{ USTCALL,	INAREG,
	SAREG,	TANY,
	SANY,	TANY,
		XSL(A),	RESC1,
		"\txld.w %r15,[AL+4]\n\tld.w %r14,[AL]\n\tcall %r14\nZC", },

/*
 * Addresses: a frame or outgoing-argument slot from %sp, data the file
 * defines from %r15.
 */
{ PLUS,		INAREG,
	SFRAME,	TANY,
	SNCON,	TANY,
		NAREG,	RESC1,
		"ZA", },

{ MINUS,	INAREG,
	SFRAME,	TANY,
	SNCON,	TANY,
		NAREG,	RESC1,
		"ZA", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SFRAME,	TANY,
		NAREG,	RESC1,
		"ZA", },

{ PLUS,		INAREG,
	SDP,	TANY,
	SDOFF,	TANY,
		NAREG,	RESC1,
		"ZE", },

/* Word arithmetic. */
{ PLUS,		INAREG,
	SAREG,	TW,
	SNCON,	TANY,
		0,	RLEFT,
		"ZK", },

{ MINUS,	INAREG,
	SAREG,	TW,
	SNCON,	TANY,
		0,	RLEFT,
		"ZK", },

{ OPSIMP,	INAREG,
	SAREG,	TW,
	SAREG,	TW,
		0,	RLEFT,
		"\tOR AL,AR\n", },

{ OPSIMP,	INAREG,
	SAREG,	TW,
	SNCON,	TANY,
		0,	RLEFT,
		"\tOI AL,AR\n", },

/* On a char or short: the same, then extended back to the register's form. */
{ OPSIMP,	INAREG,
	SAREG,	TSMALL,
	SAREG,	TW|TSMALL,
		0,	RLEFT,
		"\tOR AL,AR\nZX", },

{ OPSIMP,	INAREG,
	SAREG,	TSMALL,
	SNCON,	TANY,
		0,	RLEFT,
		"\tOI AL,AR\nZX", },

{ MUL,		INAREG,
	SAREG,	TW,
	SAREG,	TW,
		0,	RLEFT,
		"\tmlt.w AL,AR\n\tld.w AL,%alr\n", },

{ LS,		INAREG,
	SAREG,	TW,
	SAREG,	TW|TSMALL,
		0,	RLEFT,
		"\tsll AL,AR\n", },

{ LS,		INAREG,
	SAREG,	TW,
	SNCON,	TANY,
		0,	RLEFT,
		"\txsll AL,AR\n", },

{ RS,		INAREG,
	SAREG,	TSWORD,
	SAREG,	TW|TSMALL,
		0,	RLEFT,
		"\tsra AL,AR\n", },

{ RS,		INAREG,
	SAREG,	TSWORD,
	SNCON,	TANY,
		0,	RLEFT,
		"\txsra AL,AR\n", },

{ RS,		INAREG,
	SAREG,	TUWORD|TPOINT,
	SAREG,	TW|TSMALL,
		0,	RLEFT,
		"\tsrl AL,AR\n", },

{ RS,		INAREG,
	SAREG,	TUWORD|TPOINT,
	SNCON,	TANY,
		0,	RLEFT,
		"\txsrl AL,AR\n", },

{ UMINUS,	INAREG,
	SAREG,	TW,
	SANY,	TANY,
		0,	RLEFT,
		"\tnot AL,AL\n\tadd AL,1\n", },

{ COMPL,	INAREG,
	SAREG,	TW,
	SANY,	TANY,
		0,	RLEFT,
		"\tnot AL,AL\n", },

/* 64-bit arithmetic. */
{ PLUS,		INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"\tadd AL,AR\n\tadc UL,UR\n", },

{ MINUS,	INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"\tsub AL,AR\n\tsbc UL,UR\n", },

{ AND,		INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"\tand AL,AR\n\tand UL,UR\n", },

{ OR,		INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"\tor AL,AR\n\tor UL,UR\n", },

{ ER,		INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		0,	RLEFT,
		"\txor AL,AR\n\txor UL,UR\n", },

/*
 * 64 x 64 -> 64: the low words' full product, plus the low halves of the
 * two cross products in the upper word.
 */
{ MUL,		INBREG,
	SBREG,	TLL,
	SBREG,	TLL,
		NEEDS(NREG(A, 2)),	RLEFT,
		"\tmltu.w AL,AR\n\tld.w A1,%alr\n\tld.w A2,%ahr\n"
		"\tmlt.w AL,UR\n\tld.w AL,%alr\n\tadd A2,AL\n"
		"\tmlt.w UL,AR\n\tld.w UL,%alr\n\tadd UL,A2\n"
		"\tld.w AL,A1\n", },

{ UMINUS,	INBREG,
	SBREG,	TLL,
	SANY,	TANY,
		NAREG,	RLEFT,
		"\tld.w A1,0\n\tnot AL,AL\n\tnot UL,UL\n"
		"\tadd AL,1\n\tadc UL,A1\n", },

{ COMPL,	INBREG,
	SBREG,	TLL,
	SANY,	TANY,
		0,	RLEFT,
		"\tnot AL,AL\n\tnot UL,UL\n", },

{ LS,		INBREG,
	SBREG,	TLL,
	SNCON,	TANY,
		NAREG,	RLEFT,
		"ZO", },

{ RS,		INBREG,
	SBREG,	TLL,
	SNCON,	TANY,
		NAREG,	RLEFT,
		"ZO", },

/* Assignments. */
{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TW|TSMALL,
	SAREG,	TW|TSMALL,
		0,	RDEST,
		"\tld.w AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TW|TSMALL,
	SNCON,	TANY,
		0,	RDEST,
		"\txld.w AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TW,
	SOREG,	TW,
		0,	RDEST,
		"\tZPxld.w AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TCHAR,
	SOREG,	TCHAR,
		0,	RDEST,
		"\tZPxld.b AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TUCHAR,
	SOREG,	TUCHAR,
		0,	RDEST,
		"\tZPxld.ub AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TSHORT,
	SOREG,	TSHORT,
		0,	RDEST,
		"\tZPxld.h AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SAREG,	TUSHORT,
	SOREG,	TUSHORT,
		0,	RDEST,
		"\tZPxld.uh AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SOREG,	TW,
	SAREG,	TW,
		0,	RDEST,
		"\tZPxld.w AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SOREG,	TCHAR|TUCHAR,
	SAREG,	TW|TSMALL,
		0,	RDEST,
		"\tZPxld.b AL,AR\n", },

{ ASSIGN,	FOREFF|INAREG,
	SOREG,	TSHORT|TUSHORT,
	SAREG,	TW|TSMALL,
		0,	RDEST,
		"\tZPxld.h AL,AR\n", },

{ ASSIGN,	FOREFF,
	SOREG,	TW,
	SNCON,	TANY,
		NAREG,	0,
		"\txld.w A1,AR\n\tZPxld.w AL,A1\n", },

{ ASSIGN,	FOREFF,
	SOREG,	TCHAR|TUCHAR,
	SNCON,	TANY,
		NAREG,	0,
		"\txld.w A1,AR\n\tZPxld.b AL,A1\n", },

{ ASSIGN,	FOREFF,
	SOREG,	TSHORT|TUSHORT,
	SNCON,	TANY,
		NAREG,	0,
		"\txld.w A1,AR\n\tZPxld.h AL,A1\n", },

{ ASSIGN,	FOREFF|INBREG,
	SBREG,	TBIG,
	SBREG,	TBIG,
		0,	RDEST,
		"ZM", },

{ ASSIGN,	FOREFF|INBREG,
	SBREG,	TBIG,
	SNCON,	TANY,
		0,	RDEST,
		"\txld.w AL,AR\n\txld.w UL,UR\n", },

{ ASSIGN,	FOREFF|INBREG,
	SBREG,	TBIG,
	SOREG,	TBIG,
		0,	RDEST,
		"ZL", },

{ ASSIGN,	FOREFF|INBREG,
	SOREG,	TBIG,
	SBREG,	TBIG,
		0,	RDEST,
		"\tZPxld.w AL,AR\n\tZpxld.w UL,UR\n", },

{ ASSIGN,	FOREFF,
	SOREG,	TBIG,
	SNCON,	TANY,
		NAREG,	0,
		"\txld.w A1,AR\n\tZPxld.w AL,A1\n"
		"\txld.w A1,UR\n\tZpxld.w UL,A1\n", },

/* Structure copy: the destination is memory, the source an address. */
{ STASG,	INAREG|FOREFF,
	SOREG,	TANY,
	SAREG,	TPTRTO|TANY,
		NEEDS(NREG(A, 3)),	RDEST,
		"ZQ", },

/* Loads. */
{ UMUL,		INAREG,
	SANY,	TANY,
	SOREG,	TW,
		NAREG,	RESC1,
		"\tZPxld.w A1,AL\n", },

{ UMUL,		INAREG,
	SANY,	TANY,
	SOREG,	TCHAR,
		NAREG,	RESC1,
		"\tZPxld.b A1,AL\n", },

{ UMUL,		INAREG,
	SANY,	TANY,
	SOREG,	TUCHAR,
		NAREG,	RESC1,
		"\tZPxld.ub A1,AL\n", },

{ UMUL,		INAREG,
	SANY,	TANY,
	SOREG,	TSHORT,
		NAREG,	RESC1,
		"\tZPxld.h A1,AL\n", },

{ UMUL,		INAREG,
	SANY,	TANY,
	SOREG,	TUSHORT,
		NAREG,	RESC1,
		"\tZPxld.uh A1,AL\n", },

{ UMUL,		INBREG,
	SANY,	TANY,
	SOREG,	TBIG,
		NBREG,	RESC1,
		"Zl", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SAREG,	TW|TSMALL,
		NAREG,	RESC1,
		"\tld.w A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SNCON,	TANY,
		NAREG,	RESC1,
		"\txld.w A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SOREG,	TW,
		NAREG,	RESC1,
		"\tZPxld.w A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SOREG,	TCHAR,
		NAREG,	RESC1,
		"\tZPxld.b A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SOREG,	TUCHAR,
		NAREG,	RESC1,
		"\tZPxld.ub A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SOREG,	TSHORT,
		NAREG,	RESC1,
		"\tZPxld.h A1,AL\n", },

{ OPLTYPE,	INAREG,
	SANY,	TANY,
	SOREG,	TUSHORT,
		NAREG,	RESC1,
		"\tZPxld.uh A1,AL\n", },

{ OPLTYPE,	INBREG,
	SANY,	TANY,
	SBREG,	TBIG,
		NBREG,	RESC1,
		"Zm", },

{ OPLTYPE,	INBREG,
	SANY,	TANY,
	SNCON,	TANY,
		NBREG,	RESC1,
		"\txld.w A1,AL\n\txld.w U1,UL\n", },

{ OPLTYPE,	INBREG,
	SANY,	TANY,
	SOREG,	TBIG,
		NBREG,	RESC1,
		"Zl", },

/* Comparisons. */
{ OPLOG,	FORCC,
	SAREG,	TW|TSMALL,
	SAREG,	TW|TSMALL,
		0,	RESCC,
		"\tcmp AL,AR\n", },

{ OPLOG,	FORCC,
	SAREG,	TW|TSMALL,
	SNCON,	TANY,
		0,	RESCC,
		"\txcmp AL,AR\n", },

{ OPLOG,	FORCC,
	SBREG,	TBIG,
	SBREG,	TBIG,
		0,	0,
		"ZD", },

{ GOTO,		FOREFF,
	SNCON,	TANY,
	SANY,	TANY,
		0,	RNOP,
		"\tsjp LL\n", },

{ GOTO,		FOREFF,
	SAREG,	TANY,
	SANY,	TANY,
		0,	RNOP,
		"\tjp AL\n", },

#define DF(x) FORREW,SANY,TANY,SANY,TANY,NEEDS(NREWRITE),x,""
{ FLD, DF(FLD), },
{ OPLEAF, DF(NAME), },
{ OPUNARY, DF(UMINUS), },
{ OPANY, DF(BITYPE), },
{ FREE,	FREE,	FREE,	FREE,	FREE,	FREE,	0,	FREE,	"help; I'm in trouble\n" },
};

int tablesize = sizeof(table)/sizeof(table[0]);
