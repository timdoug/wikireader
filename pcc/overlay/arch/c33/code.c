/*
 * Copyright (c) 2026 The WikiReader project.
 * Copyright (c) 2007 Gregory McGarry (g.mcgarry@ieee.org).
 * Copyright (c) 2003 Anders Magnusson (ragge@ludd.luth.se).
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission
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
 * Pass 1 for the C33: sections, symbols, and the calling convention.
 *
 * Arguments (ABI.md): integers, pointers and floats take %r6-%r9 in turn;
 * a 64-bit value takes the next two, with no even-pair rule, and one that
 * starts in %r9 runs on into %r10. A double that would start in %r9 goes
 * on the stack instead and takes no register. A structure of 1, 2, 4 or 8
 * bytes travels in registers, any other one on the stack, by value. An
 * argument that does not get a register goes in the next word-aligned stack
 * slot, at [%sp] onwards when the call is made. Anonymous arguments are
 * always on the stack, and so is a copy of the last named argument of a
 * variadic function, where va_start finds the anonymous ones after it.
 *
 * A structure of 1, 2, 4 or 8 bytes is returned in %r4 (%r4:%r5); any other
 * one through a hidden pointer in %r6, which the callee returns in %r4.
 */

#include <assert.h>

#include "pass1.h"

#ifndef LANG_CXX
#define NODE P1ND
#define talloc p1alloc
#define tcopy p1tcopy
#define nfree p1nfree
#undef n_df
#define n_df pdf
#undef n_type
#define n_type ptype
#define n_qual pqual
#endif

static int rvnr;	/* the TEMP holding the hidden struct-return pointer */

void
setseg(int seg, char *name)
{
	switch (seg) {
	case PROG: name = ".section .text"; break;
	case DATA:
	case LDATA:
	case PICDATA:
	case PICLDATA: name = ".section .data"; break;
	case UDATA: name = ".section .bss"; break;
	/*
	 * Constant data can hold addresses, which the program's startup
	 * code or ld.so relocate: keep it in the data segment.
	 */
	case RDATA:
	case PICRDATA: name = ".section .data.rel.ro,\"aw\",@progbits"; break;
	case STRNG: name = ".section .rodata"; break;
	case TLSDATA: name = ".section .tdata,\"awT\",@progbits"; break;
	case TLSUDATA: name = ".section .tbss,\"awT\",@nobits"; break;
	/* musl runs .init_array and .fini_array; they hold entry points. */
	case CTORS: name = ".section .init_array,\"aw\""; break;
	case DTORS: name = ".section .fini_array,\"aw\""; break;
	case NMSEG:
		printf("\t.section %s,\"a%c\",@progbits\n", name,
		    cftnsp ? 'x' : 'w');
		return;
	}
	printf("\t%s\n", name);
}

void
defloc(struct symtab *sp)
{
	char *name;

	name = getexname(sp);
	if (sp->sclass == EXTDEF) {
		printf("\t.global %s\n", name);
		if (ISFTN(sp->stype)) {
			printf("\t.type %s,@function\n", name);
		} else {
			printf("\t.type %s,@object\n", name);
			printf("\t.size %s,%d\n", name,
			    (int)tsize(sp->stype, sp->sdf, sp->sss)/SZCHAR);
		}
	}
	if (sp->slevel == 0)
		printf("%s:\n", name);
	else
		printf(LABFMT ":\n", sp->soffset);
}

/* Is a structure of sz bytes passed and returned in registers? */
static int
regstruct(int sz)
{
	return sz == 1 || sz == 2 || sz == 4 || sz == 8;
}

/*
 * The argument register an argument starts in, counted from %r6, or -1 for
 * the stack.  *nreg counts the registers taken so far.
 */
static int
argreg(TWORD t, union dimfun *df, struct ssdesc *ss, int *nreg)
{
	int sz = (int)(tsize(t, df, ss) / SZCHAR), r;

	if (*nreg >= NARGREGS)
		return -1;
	if (ISSOU(t) && !regstruct(sz))
		return -1;
	if ((t == DOUBLE || t == LDOUBLE) && *nreg == NARGREGS - 1)
		return -1;
	r = *nreg;
	*nreg += (sz + 3) / 4;
	return r;
}

/* The register (or pair) for a scalar starting in argument register r. */
static int
argregno(TWORD t, int r)
{
	if (szty(t) == 2)
		return R6R7 + r;
	return R6 + r;
}

/* Bytes an argument takes on the stack. */
static int
argbytes(TWORD t, union dimfun *df, struct ssdesc *ss)
{
	return (int)((tsize(t, df, ss) / SZCHAR + 3) & ~3);
}

/* A new automatic of the given size and alignment, in bits. */
static int
newauto(int bits, int al)
{
	autooff += bits;
	SETOFF(autooff, al);
	if (autooff > maxautooff)
		maxautooff = autooff;
	return -autooff;
}

/* *(type *)(FP + off), off in bytes. */
static NODE *
frameref(TWORD t, int off)
{
	NODE *p;

	p = block(REG, NIL, NIL, INCREF(t), 0, 0);
	regno(p) = FPREG;
	p = block(PLUS, p, bcon(off), INCREF(t), 0, 0);
	return block(UMUL, p, NIL, t, 0, 0);
}

/* *(type *)(%sp + off), an outgoing stack argument slot. */
static NODE *
stackslot(TWORD t, union dimfun *df, struct ssdesc *ss, int off)
{
	NODE *p;

	p = block(REG, NIL, NIL, INCREF(t), df, ss);
	regno(p) = SP;
	if (off)
		p = block(PLUS, p, bcon(off), INCREF(t), df, ss);
	return block(UMUL, p, NIL, t, df, ss);
}

/*
 * n bytes (1 to 4) at address TEMP tnr plus off, as an unsigned word, read
 * a byte at a time unless al (the alignment in bytes) allows a wider load.
 */
static NODE *
loadbytes(int tnr, int off, int n, int al)
{
	NODE *p, *q;
	TWORD t;
	int k;

	t = n == 4 && al >= 4 ? UNSIGNED : n == 2 && al >= 2 ? USHORT :
	    n == 1 ? UCHAR : 0;
	if (t) {
		p = tempnode(tnr, PTR+UCHAR, 0, 0);
		if (off)
			p = block(PLUS, p, bcon(off), PTR+UCHAR, 0, 0);
		p = block(PCONV, p, NIL, INCREF(t), 0, 0);
		p = block(UMUL, p, NIL, t, 0, 0);
		if (t != UNSIGNED)
			p = block(SCONV, p, NIL, UNSIGNED, 0, 0);
		return p;
	}
	p = NIL;
	for (k = 0; k < n; k++) {
		q = loadbytes(tnr, off + k, 1, 1);
		if (k)
			q = block(LS, q, bcon(8 * k), UNSIGNED, 0, 0);
		p = p ? block(OR, p, q, UNSIGNED, 0, 0) : q;
	}
	return p;
}

/* A structure of 1, 2, 4 or 8 bytes at TEMP tnr, as a register value. */
static NODE *
loadstruct(int tnr, int sz, int al)
{
	NODE *lo, *hi;

	if (sz < 8)
		return loadbytes(tnr, 0, sz, al);
	lo = block(SCONV, loadbytes(tnr, 0, 4, al), NIL, ULONGLONG, 0, 0);
	hi = block(SCONV, loadbytes(tnr, 4, 4, al), NIL, ULONGLONG, 0, 0);
	hi = block(LS, hi, bcon(32), ULONGLONG, 0, 0);
	return block(OR, lo, hi, ULONGLONG, 0, 0);
}

/*
 * Beginning of a function: move register arguments to TEMPs, or to
 * automatics, and point stack arguments at their slots.
 */
void
bfcode(struct symtab **sp, int cnt)
{
	struct symtab *s;
	NODE *p, *q;
	TWORD t;
	int i, k, r, nreg = 0, stk = 0, ell = 0, sz, off;

	if (cftnsp->sdf && cftnsp->sdf->dlst)
		ell = pr_hasell(cftnsp->sdf->dlst);

	t = DECREF(cftnsp->stype);
	if (ISSOU(t) &&
	    !regstruct((int)(tsize(t, cftnsp->sdf, cftnsp->sss) / SZCHAR))) {
		p = tempnode(0, INCREF(t), cftnsp->sdf, cftnsp->sss);
		rvnr = regno(p);
		q = block(REG, NIL, NIL, INCREF(t), cftnsp->sdf, cftnsp->sss);
		regno(q) = R6;
		ecomp(buildtree(ASSIGN, p, q));
		nreg = 1;
	}

	for (i = 0; i < cnt; i++) {
		if ((s = sp[i]) == NULL)
			continue;
		t = s->stype;
		r = argreg(t, s->sdf, s->sss, &nreg);
		if (r < 0 || (ell && i == cnt - 1)) {
			/* In its stack slot, where the caller put it. */
			s->soffset = ARGINIT + stk * SZCHAR;
			stk += argbytes(t, s->sdf, s->sss);
			continue;
		}
		if (ISSOU(t)) {
			/* Give the structure a word-aligned home of its own. */
			sz = (int)(tsize(t, s->sdf, s->sss) / SZCHAR);
			off = newauto(((sz + 3) & ~3) * SZCHAR, SZINT);
			s->soffset = off;
			for (k = 0; k < (sz + 3) / 4; k++) {
				q = block(REG, NIL, NIL, INT, 0, 0);
				regno(q) = R6 + r + k;
				p = frameref(INT, off / SZCHAR + 4 * k);
				ecomp(buildtree(ASSIGN, p, q));
			}
			continue;
		}
		q = block(REG, NIL, NIL, t, s->sdf, s->sss);
		regno(q) = argregno(t, r);
		if (xtemps) {
			p = tempnode(0, t, s->sdf, s->sss);
			s->soffset = regno(p);
			s->sflags |= STNODE;
		} else {
			s->soffset = newauto((int)tsize(t, s->sdf, s->sss),
			    talign(t, s->sss));
			p = nametree(s);
		}
		ecomp(buildtree(ASSIGN, p, q));
	}
}

/*
 * End of a function. For a structure result, %r4 holds the address of the
 * value; load it into %r4 (%r4:%r5), or copy it to the caller's buffer and
 * return that.
 */
void
efcode(void)
{
	NODE *p, *q;
	TWORD t;
	int sz, tnr;

	t = DECREF(cftnsp->stype);
	if (!ISSOU(t))
		return;
	sz = (int)(tsize(t, cftnsp->sdf, cftnsp->sss) / SZCHAR);

	q = block(REG, NIL, NIL, INCREF(t), cftnsp->sdf, cftnsp->sss);
	regno(q) = R4;
	p = tempnode(0, INCREF(t), cftnsp->sdf, cftnsp->sss);
	tnr = regno(p);
	ecomp(buildtree(ASSIGN, p, q));

	if (regstruct(sz)) {
		p = loadstruct(tnr, sz,
		    (int)(talign(t, cftnsp->sss) / SZCHAR));
		q = block(REG, NIL, NIL, sz == 8 ? ULONGLONG : UNSIGNED, 0, 0);
		regno(q) = sz == 8 ? R4R5 : R4;
		ecomp(buildtree(ASSIGN, q, p));
		return;
	}

	q = tempnode(tnr, INCREF(t), cftnsp->sdf, cftnsp->sss);
	q = buildtree(UMUL, q, NIL);
	p = tempnode(rvnr, INCREF(t), cftnsp->sdf, cftnsp->sss);
	p = buildtree(UMUL, p, NIL);
	ecomp(buildtree(ASSIGN, p, q));

	q = tempnode(rvnr, INCREF(t), cftnsp->sdf, cftnsp->sss);
	p = block(REG, NIL, NIL, INCREF(t), cftnsp->sdf, cftnsp->sss);
	regno(p) = R4;
	ecomp(buildtree(ASSIGN, p, q));
}

void
ejobcode(int flag)
{
	printf("\t.ident \"PCC: %s\"\n", VERSSTR);
	printf("\t.section .note.GNU-stack,\"\",@progbits\n");
}

void
bjobcode(void)
{
	extern void c33_bjob(void);

	c33_bjob();
}

void
fldty(struct symtab *p)
{
}

int
mygenswitch(int num, TWORD type, struct swents **p, int n)
{
	return SW_SIMPLE;
}

/*
 * Arguments, in the order they are evaluated. The argument list of a CALL
 * is evaluated from its last element to its first.
 */
#define	MAXSEQ	256
static NODE *seq[MAXSEQ];
static int nseq;

static void
emitseq(NODE *p)
{
	/* A structure assignment's value is not wanted here. */
	if (p->n_op == UMUL && p->n_left->n_op == STASG)
		p = nfree(p);
	if (nseq == MAXSEQ)
		cerror("too many arguments");
	seq[nseq++] = p;
}

/*
 * Fixup arguments to pass pointer-to-struct as first argument.
 */
static NODE *
retstruct(NODE *p)
{
	NODE *l, *r, *t, *q;
	TWORD ty;

	l = p->n_left;
	r = p->n_right;

	ty = DECREF(DECREF(l->n_type));

	/*
	 * An automatic of the structure's size: pass 2 gives a TEMP whose
	 * address is taken one word of stack, whatever its type.
	 */
	q = frameref(ty, newauto((int)tsize(ty, l->n_df, l->pss),
	    talign(ty, l->pss)) / SZCHAR);
	q->n_df = l->n_df;
	q->pss = l->pss;
	q = buildtree(ADDROF, q, NIL);

	if (r == NIL) {
		p->n_right = q;
	} else if (r->n_op != CM) {
		p->n_right = block(CM, q, r, INCREF(ty), l->n_df, l->pss);
	} else {
		for (t = r; t->n_left->n_op == CM; t = t->n_left)
			;
		t->n_left = block(CM, q, t->n_left, INCREF(ty),
		    l->n_df, l->pss);
	}
	return p;
}

/*
 * Place one argument: in registers, on the stack, or both. The list is
 * evaluated as one expression, so it holds no TEMP: the optimizer can
 * reduce an assignment to a TEMP to a bare leaf, which pass 2 cannot
 * evaluate for effect.
 */
static void
movearg(NODE *a, int named, int last, int *nreg, int *stk)
{
	NODE *p, *q;
	TWORD t = a->n_type;
	union dimfun *df = a->n_df;
	struct ssdesc *ss = a->pss;
	int r, k, sz, off;

	if (a->n_op == STARG) {
		/* A structure, by value. */
		p = buildtree(UMUL, a->n_left, NIL);
		nfree(a);
		sz = (int)(tsize(t, df, ss) / SZCHAR);
		r = named ? argreg(t, df, ss, nreg) : -1;
		if (r < 0) {
			emitseq(buildtree(ASSIGN, stackslot(t, df, ss, *stk), p));
			*stk += argbytes(t, df, ss);
			return;
		}
		/* Through a word-aligned automatic of its own. */
		off = newauto(((sz + 3) & ~3) * SZCHAR, SZINT) / SZCHAR;
		q = frameref(t, off);
		q->n_df = df;
		q->pss = ss;
		emitseq(buildtree(ASSIGN, q, p));
		for (k = 0; k < (sz + 3) / 4; k++) {
			q = block(REG, NIL, NIL, UNSIGNED, 0, 0);
			regno(q) = R6 + r + k;
			emitseq(buildtree(ASSIGN, q, frameref(UNSIGNED, off + 4*k)));
		}
		if (last) {
			p = frameref(t, off);
			p->n_df = df;
			p->pss = ss;
			emitseq(buildtree(ASSIGN, stackslot(t, df, ss, *stk), p));
			*stk += argbytes(t, df, ss);
		}
		return;
	}

	/* char, short and _Bool travel as int. */
	if (t < INT || t == BOOL) {
		a = block(SCONV, a, NIL,
		    ISUNSIGNED(t) || t == BOOL ? UNSIGNED : INT, 0, 0);
		t = a->n_type;
		df = 0, ss = 0;
	}
	r = named ? argreg(t, df, ss, nreg) : -1;
	if (r >= 0) {
		q = block(REG, NIL, NIL, t, df, ss);
		regno(q) = argregno(t, r);
		emitseq(buildtree(ASSIGN, q, a));
		if (last) {
			/* And a copy on the stack, from the register. */
			q = block(REG, NIL, NIL, t, df, ss);
			regno(q) = argregno(t, r);
			emitseq(buildtree(ASSIGN, stackslot(t, df, ss, *stk), q));
			*stk += argbytes(t, df, ss);
		}
	} else {
		q = stackslot(t, df, ss, *stk);
		emitseq(buildtree(ASSIGN, q, a));
		*stk += argbytes(t, df, ss);
	}
}

/*
 * Called with a function call with arguments as argument.
 * This is done early in buildtree() and only done once.
 */
NODE *
funcode(NODE *p)
{
	NODE *l = p->n_left, *r, *args[MAXSEQ];
	struct attr *ap;
	TWORD rt;
	int nargs, i, nnamed = -1, ell = 0, hidden = 0, nreg = 0, stk = 0;
	int named, last, n;

	rt = DECREF(DECREF(l->n_type));
	if (l->n_df && l->n_df[0].dlst)
		nnamed = pr_nnamed(l->n_df[0].dlst, &ell);

	if (ISSOU(rt)) {
		if (!regstruct((int)(tsize(rt, l->n_df, l->pss) / SZCHAR))) {
			p = retstruct(p);
			hidden = 1;
		} else {
			/* An 8-byte home for the result, see ZS in local2.c. */
			ap = attr_new(ATTR_C33_STRET, 1);
			ap->iarg(0) = newauto(64, SZINT) / SZCHAR;
			p->n_ap = attr_add(p->n_ap, ap);
		}
	}

	nargs = 0;
	for (r = p->n_right; r && r->n_op == CM; r = r->n_left)
		nargs++;
	if (p->n_right)
		nargs++;
	if (nargs > MAXSEQ)
		cerror("too many arguments");
	i = nargs;
	for (r = p->n_right; r && r->n_op == CM; r = nfree(r))
		args[--i] = r->n_right;
	if (r)
		args[--i] = r;

	nseq = 0;
	for (i = 0; i < nargs; i++) {
		n = i - hidden;
		named = !ell || n < nnamed;
		last = ell && n == nnamed - 1;
		movearg(args[i], named, last, &nreg, &stk);
	}

	/* The last element of the list is evaluated first. */
	r = NIL;
	for (i = nseq - 1; i >= 0; i--)
		r = r ? block(CM, r, seq[i], INT, 0, 0) : seq[i];
	p->n_right = r;
	if (r == NIL)
		p->n_op += (UCALL - CALL);
	return p;
}

NODE *
builtin_frame_address(const struct bitable *bt, NODE *a)
{
	uerror("__builtin_frame_address is not supported on this target");
	return bcon(0);
}

NODE *
builtin_return_address(const struct bitable *bt, NODE *a)
{
	uerror("__builtin_return_address is not supported on this target");
	return bcon(0);
}

NODE *
builtin_cfa(const struct bitable *bt, NODE *a)
{
	uerror("__builtin_dwarf_cfa is not supported on this target");
	return bcon(0);
}
