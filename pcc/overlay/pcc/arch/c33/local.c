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
 * Pass 1 tree rewriting for the C33.
 *
 * The C33 has no floating point and no divide instruction, so floating
 * point arithmetic, comparisons and conversions, integer division and
 * 64-bit multiplication, division and variable shifts become calls to
 * libgcc here. As calls, pass 1 moves them out of other calls' argument
 * lists, and the register allocator knows what they clobber.
 */

#include <assert.h>
#include <string.h>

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

/*
 * libgcc's functions, as symbols private to the back end, so that a
 * declaration in the program neither hides nor changes them.
 */
static struct symtab *
helper(char *name, TWORD rt)
{
	static struct hl {
		struct hl *next;
		struct symtab *sp;
	} *list;
	struct hl *h;
	struct symtab *sp;

	for (h = list; h; h = h->next)
		if (strcmp(h->sp->sname, name) == 0)
			return h->sp;
	sp = permalloc(sizeof(struct symtab));
	memset(sp, 0, sizeof(struct symtab));
	sp->sname = addname(name);
	sp->sclass = EXTERN;
	sp->stype = INCREF(rt) + (FTN-PTR);
	h = permalloc(sizeof(struct hl));
	h->sp = sp;
	h->next = list;
	list = h;
	return sp;
}

void
c33_bjob(void)
{
}

/* A call to a libgcc function, with one or two arguments. */
static NODE *
libcall(char *name, TWORD rt, NODE *a1, NODE *a2)
{
	struct symtab *sp = helper(name, rt);
	NODE *f, *p;

	f = xbcon(0, sp, INCREF(sp->stype));
	p = block(CALL, f, a2 ? block(CM, a1, a2, INT, 0, 0) : a1,
	    rt, 0, 0);
	p = funcode(p);
	return clocal(p);
}

static int
isfloat(TWORD t)
{
	return t == FLOAT || t == DOUBLE || t == LDOUBLE;
}

/* The libgcc mode suffix of a floating type: sf or df. */
static char *
fmode(TWORD t)
{
	return t == FLOAT ? "sf" : "df";
}

static NODE *
fcall(char *pre, TWORD t, char *post, TWORD rt, NODE *a1, NODE *a2)
{
	char buf[32];

	snprintf(buf, sizeof(buf), "__%s%s%s", pre, fmode(t), post);
	return libcall(buf, rt, a1, a2);
}

/* Floating point arithmetic, comparisons, and negation. */
static NODE *
floatop(NODE *p)
{
	NODE *l = p->n_left, *r = p->n_right;
	TWORD t = p->n_type;
	char *op;
	int o = p->n_op;

	switch (o) {
	case PLUS: op = "add"; break;
	case MINUS: op = "sub"; break;
	case MUL: op = "mul"; break;
	case DIV: op = "div"; break;
	case UMINUS:
		nfree(p);
		return fcall("neg", t, "2", t, l, NIL);
	case EQ: op = "eq"; break;
	case NE: op = "ne"; break;
	case LT: op = "lt"; break;
	case LE: op = "le"; break;
	case GT: op = "gt"; break;
	case GE: op = "ge"; break;
	default:
		return p;
	}
	if (o >= EQ && o <= GT) {
		/* __ltdf2 (a, b) < 0 when a < b, and so on. */
		t = l->n_type;
		p->n_left = fcall(op, t, "2", INT, l, r);
		p->n_right = bcon(0);
		return p;
	}
	nfree(p);
	return fcall(op, t, "3", t, l, r);
}

/* Conversions to and from floating point. */
static NODE *
floatconv(NODE *p)
{
	NODE *l = p->n_left;
	TWORD t = p->n_type, lt = l->n_type;

	if (isfloat(t) && isfloat(lt)) {
		nfree(p);
		if ((t == FLOAT) == (lt == FLOAT)) {
			l->n_type = t;
			return l;
		}
		if (t == FLOAT)
			return libcall("__truncdfsf2", FLOAT, l, NIL);
		return libcall("__extendsfdf2", DOUBLE, l, NIL);
	}
	if (isfloat(t)) {
		/* From an integer. */
		if (lt < INT || lt == BOOL) {
			p->n_left = block(SCONV, l, NIL, INT, 0, 0);
			return clocal(p);
		}
		nfree(p);
		switch (lt) {
		case INT: case LONG:
			return libcall(t == FLOAT ? "__floatsisf" :
			    "__floatsidf", t, l, NIL);
		case UNSIGNED: case ULONG:
			return libcall(t == FLOAT ? "__floatunsisf" :
			    "__floatunsidf", t, l, NIL);
		case LONGLONG:
			return libcall(t == FLOAT ? "__floatdisf" :
			    "__floatdidf", t, l, NIL);
		case ULONGLONG:
			return libcall(t == FLOAT ? "__floatundisf" :
			    "__floatundidf", t, l, NIL);
		default:
			/* A pointer. */
			return libcall(t == FLOAT ? "__floatunsisf" :
			    "__floatunsidf", t,
			    block(SCONV, l, NIL, UNSIGNED, 0, 0), NIL);
		}
	}
	/* To an integer. */
	if (t == BOOL) {
		p->n_left = fcall("ne", lt, "2", INT, l, bcon(0));
		p->n_left->n_type = INT;
		return p;
	}
	if (t < INT) {
		p->n_left = floatconv(block(SCONV, l, NIL, INT, 0, 0));
		return p;
	}
	nfree(p);
	switch (t) {
	case INT: case LONG:
		return libcall(lt == FLOAT ? "__fixsfsi" : "__fixdfsi", t,
		    l, NIL);
	case UNSIGNED: case ULONG:
		return libcall(lt == FLOAT ? "__fixunssfsi" : "__fixunsdfsi",
		    t, l, NIL);
	case LONGLONG:
		return libcall(lt == FLOAT ? "__fixsfdi" : "__fixdfdi", t,
		    l, NIL);
	case ULONGLONG:
		return libcall(lt == FLOAT ? "__fixunssfdi" : "__fixunsdfdi",
		    t, l, NIL);
	default:
		return libcall(lt == FLOAT ? "__fixunssfsi" : "__fixunsdfsi",
		    t, l, NIL);
	}
}

/* Integer division, and the 64-bit operations the table leaves out. */
static NODE *
intop(NODE *p)
{
	NODE *l = p->n_left, *r = p->n_right;
	TWORD t = p->n_type;
	int ll = DEUNSIGN(t) == LONGLONG, u = ISUNSIGNED(t) || ISPTR(t);
	char *name;

	switch (p->n_op) {
	case DIV:
		name = ll ? (u ? "__udivdi3" : "__divdi3") :
		    (u ? "__udivsi3" : "__divsi3");
		break;
	case MOD:
		name = ll ? (u ? "__umoddi3" : "__moddi3") :
		    (u ? "__umodsi3" : "__modsi3");
		break;
	case LS:
	case RS:
		if (!ll || r->n_op == ICON)
			return p;
		name = p->n_op == LS ? "__ashldi3" :
		    u ? "__lshrdi3" : "__ashrdi3";
		if (r->n_type != INT)
			r = block(SCONV, r, NIL, INT, 0, 0);
		break;
	default:
		return p;
	}
	nfree(p);
	return libcall(name, t, l, r);
}

/*
 * clocal() is called to do local transformations on
 * an expression tree before being sent to the backend.
 */
NODE *
clocal(NODE *p)
{
	struct symtab *q;
	NODE *l, *r;
	int o, tmpnr, isptrvoid = 0;

	o = p->n_op;
	switch (o) {

	case USTCALL:
		/*
		 * funcode() sees only calls with arguments: give one without
		 * its hidden pointer or its result home here.
		 */
		if (attr_find(p->n_ap, ATTR_C33_STRET) == NULL) {
			p->n_op = STCALL;
			p->n_right = NIL;
			p = funcode(p);
		}
		/* FALLTHROUGH */
	case CALL:
	case STCALL:
	case UCALL:
		if (p->n_type == VOID)
			break;
		if (p->n_type == PTR+VOID)
			isptrvoid = 1;
		r = tempnode(0, p->n_type, p->n_df, p->pss);
		tmpnr = regno(r);
		r = block(ASSIGN, r, p, p->n_type, p->n_df, p->pss);

		p = tempnode(tmpnr, r->n_type, r->n_df, r->pss);
		if (isptrvoid) {
			p = block(PCONV, p, NIL, PTR+VOID, p->n_df, 0);
		}
		p = buildtree(COMOP, r, p);
		break;

	case NAME:
		if ((q = p->n_sp) == NULL)
			return p;
		if (blevel == 0)
			return p;

		switch (q->sclass) {
		case PARAM:
		case AUTO:
			/* fake up a structure reference */
			r = block(REG, NIL, NIL, PTR+STRTY, 0, 0);
			slval(r, 0);
			r->n_rval = FPREG;
			p = stref(block(STREF, r, p, 0, 0, 0));
			break;
		case REGISTER:
			p->n_op = REG;
			slval(p, 0);
			p->n_rval = q->soffset;
			break;
		default:
			if (q->sflags & STLS)
				uerror("thread-local storage is not supported "
				    "on this target");
			break;
		}
		break;

	case FORCE:
		/* put return value in return reg */
		p->n_op = ASSIGN;
		p->n_right = p->n_left;
		p->n_left = block(REG, NIL, NIL, p->n_type, 0, 0);
		p->n_left->n_rval = p->n_left->n_type == BOOL ?
		    RETREG(BOOL_TYPE) : RETREG(p->n_type);
		break;

	case PLUS:
	case MINUS:
	case MUL:
	case DIV:
	case UMINUS:
		if (blevel > 0 && isfloat(p->n_type))
			return floatop(p);
		if (blevel > 0)
			return intop(p);
		break;

	case MOD:
	case LS:
	case RS:
		if (blevel > 0)
			return intop(p);
		break;

	case EQ:
	case NE:
	case LT:
	case LE:
	case GT:
	case GE:
		if (blevel > 0 && isfloat(p->n_left->n_type))
			return floatop(p);
		break;

	case SCONV:
		l = p->n_left;
		if (p->n_type == l->n_type) {
			nfree(p);
			return l;
		}
		/* A constant converts at compile time. */
		if ((l->n_op == FCON || (l->n_op == ICON && l->n_sp == NULL)) &&
		    concast(l, p->n_type)) {
			nfree(p);
			return l;
		}
		if (blevel > 0 && l->n_op != ICON && l->n_op != FCON &&
		    (isfloat(p->n_type) || isfloat(l->n_type)))
			return floatconv(p);
		if ((p->n_type & TMASK) == 0 && (l->n_type & TMASK) == 0 &&
		    tsize(p->n_type, p->n_df, p->pss) ==
		    tsize(l->n_type, l->n_df, l->pss)) {
			if (!isfloat(p->n_type) && !isfloat(l->n_type)) {
				if (l->n_op == NAME || l->n_op == UMUL ||
				    l->n_op == TEMP) {
					l->n_type = p->n_type;
					nfree(p);
					return l;
				}
			}
		}

		if (l->n_op == ICON) {
			CONSZ val = glval(l);

			if (!ISPTR(p->n_type)) /* Pointers don't need to be conv'd */
			switch (p->n_type) {
			case BOOL:
				val = val != 0;
				break;
			case CHAR:
				val = (signed char)val;
				break;
			case UCHAR:
				val = val & 0377;
				break;
			case SHORT:
				val = (short)val;
				break;
			case USHORT:
				val = val & 0177777;
				break;
			case ULONG:
			case UNSIGNED:
				val = val & 0xffffffff;
				break;
			case LONG:
			case INT:
				val = (int)val;
				break;
			case LONGLONG:
			case ULONGLONG:
				break;
			default:
				/* Let the front end fold a floating one. */
				return p;
			}
			slval(l, val);
			l->n_type = p->n_type;
			l->n_ap = 0;
			nfree(p);
			return l;
		}
		break;

	case PCONV:
		l = p->n_left;
		if (l->n_op == ICON) {
			slval(l, (unsigned)glval(l));
			goto delp;
		}
		if (l->n_type < INT || DEUNSIGN(l->n_type) == LONGLONG) {
			p->n_left = block(SCONV, l, NIL, UNSIGNED, 0, 0);
			break;
		}
		if (l->n_op == SCONV)
			break;
		if (l->n_op == ADDROF && l->n_left->n_op == TEMP)
			goto delp;
		if (p->n_type > BTMASK && l->n_type > BTMASK)
			goto delp;
		break;

	delp:
		l->n_type = p->n_type;
		l->n_qual = p->n_qual;
		l->n_df = p->n_df;
		l->pss = p->pss;
		nfree(p);
		p = l;
		break;
	}
	return p;
}

/*
 * Tell pass 2 how to reach the symbol behind a NAME or a named ICON.
 */
static void
classify(NODE *p)
{
	struct symtab *sp = p->n_sp;
	struct attr *ap;
	int kind;

	if (ISFTN(sp->stype))
		kind = sp->sclass == STATIC ? C33_LOCALFN : C33_EXTFN;
	else if ((sp->sflags & SMASK) == SSTRING)
		kind = C33_OTHER;
	else if (sp->sclass == STATIC || sp->sclass == EXTDEF)
		kind = C33_LOCALDATA;
	else
		kind = C33_OTHER;
	ap = attr_new(ATTR_C33_SYM, 1);
	ap->iarg(0) = kind;
	p->n_ap = attr_add(p->n_ap, ap);
}

/*
 * Called before sending the tree to the backend.
 */
void
myp2tree(NODE *p)
{
	struct symtab *sp;

	if ((p->n_op == NAME || p->n_op == ICON) && p->n_sp != NULL) {
		classify(p);
		return;
	}
	if (p->n_op != FCON)
		return;

	/* A floating constant: a word or two of read-only data. */
	sp = permalloc(sizeof(struct symtab));
	memset(sp, 0, sizeof(struct symtab));
	sp->sclass = STATIC;
	sp->slevel = 1; /* fake numeric label */
	sp->soffset = getlab();
	sp->stype = p->n_type;
	sp->squal = (CON >> TSHIFT);

	printf("\t.pushsection .data.rel.ro,\"aw\",@progbits\n");
	printf("\t.align 2\n");
	defloc(sp);
	inval(0, (int)tsize(sp->stype, sp->sdf, sp->sss), p);
	printf("\t.popsection\n");

	p->n_op = NAME;
	slval(p, 0);
	p->n_sp = sp;
	classify(p);
}

/*
 * Called during the first pass to determine if a NAME can be addressed.
 */
int
andable(NODE *p)
{
	return 1;
}

/*
 * Return 1 if a variable of type 't' is OK to put in register.
 */
int
cisreg(TWORD t)
{
	return 1;
}

/*
 * Allocate bits from the stack for dynamic-sized arrays.
 */
void
spalloc(NODE *t, NODE *p, OFFSZ off)
{
	uerror("variable-length arrays are not supported on this target");
}

/*
 * Print an integer constant node, may be associated with a label.
 * Do not free the node after use.
 */
int
ninval(CONSZ off, int fsz, NODE *p)
{
	struct symtab *q;
	uint32_t *ufp;
	TWORD t;
	int nbits, i;

	t = p->n_type;
	if (t > BTMASK)
		t = UNSIGNED; /* pointer */

	switch (t) {
	case LONGLONG:
	case ULONGLONG:
		if (p->n_sp != NULL)
			uerror("element not constant");
		printf("\t.long 0x%x\n", (unsigned)(glval(p) & 0xffffffff));
		printf("\t.long 0x%x\n", (unsigned)((U_CONSZ)glval(p) >> 32));
		return 1;
	case INT:
	case UNSIGNED:
	case LONG:
	case ULONG:
		if (p->n_op == FCON)
			return 0;
		printf("\t.long ");
		if ((q = p->n_sp) == NULL) {
			printf("0x%x\n", (unsigned)glval(p));
			return 1;
		}
		if (ISFTN(q->stype)) {
			/* A function pointer is its descriptor. */
			if (glval(p) != 0)
				uerror("offset from a function address");
			printf("funcdesc(%s)\n", getexname(q));
			return 1;
		}
		if (q->sclass == STATIC && q->slevel > 0) {
			int o = q->soffset;
			printf(LABFMT, o < 0 ? -o : o);
			if ((q->sflags & SMASK) == SSTRING)
				q->sflags |= SASG;
		} else
			printf("%s", getexname(q));
		if (glval(p))
			printf("%+lld", (long long)glval(p));
		printf("\n");
		return 1;
	case FLOAT:
	case DOUBLE:
	case LDOUBLE:
		if (p->n_op != FCON)
			return 0;
		ufp = soft_toush(p->n_scon, t, &nbits);
		for (i = 0; i < (int)tsize(t, 0, 0); i += SZINT)
			printf("\t.long 0x%x\n", i < nbits ? ufp[i/SZINT] : 0);
		return 1;
	default:
		return 0;
	}
}

char *
exname(char *p)
{
	return (p == NULL ? "" : p);
}

/*
 * Map types which are not defined on the local machine.
 */
TWORD
ctype(TWORD type)
{
	switch (BTYPE(type)) {
	case LONG:
		MODTYPE(type,INT);
		break;
	case ULONG:
		MODTYPE(type,UNSIGNED);
		break;
	}
	return (type);
}

void
calldec(NODE *p, NODE *q)
{
}

void
extdec(struct symtab *q)
{
}

/*
 * An uninitialised variable: a definition in .bss, never a common symbol,
 * since the data pointer reaches it directly.
 */
void
defzero(struct symtab *sp)
{
	int off, al;
	char *name;

	off = (int)(tsize(sp->stype, sp->sdf, sp->sss) + SZCHAR - 1) / SZCHAR;
	al = talign(sp->stype, sp->sss) / SZCHAR;
	name = getexname(sp);
	printf("\t.pushsection .bss\n");
	printf("\t.align %d\n", al >= 4 ? 2 : al == 2 ? 1 : 0);
	if (sp->slevel == 0) {
		if (sp->sclass != STATIC) {
			printf("\t.global %s\n", name);
			printf("\t.type %s,@object\n", name);
			printf("\t.size %s,%d\n", name, off);
		}
		printf("%s:\n", name);
	} else
		printf(LABFMT ":\n", sp->soffset);
	printf("\t.zero %d\n", off > 0 ? off : 1);
	printf("\t.popsection\n");
}

char *nextsect;
static int constructor;
static int destructor;

/*
 * Give target the opportunity of handling pragmas.
 */
int
mypragma(char *str)
{
	char *a2 = pragtok(NULL);

	if (strcmp(str, "tls") == 0) {
		uerror("thread-local storage not supported for this target");
		return 1;
	}
	if (strcmp(str, "constructor") == 0 || strcmp(str, "init") == 0) {
		constructor = 1;
		return 1;
	}
	if (strcmp(str, "destructor") == 0 || strcmp(str, "fini") == 0) {
		destructor = 1;
		return 1;
	}
	if (strcmp(str, "section") == 0 && a2 != NULL) {
		nextsect = newstring(a2, strlen(a2));
		return 1;
	}

	return 0;
}

/*
 * Called when a identifier has been declared, to give target last word.
 * Constructor tables hold entry points, as ARM FDPIC's do.
 */
void
fixdef(struct symtab *sp)
{
	if ((constructor || destructor) && (sp->sclass != PARAM)) {
		printf("\t.pushsection .%s_array,\"aw\"\n",
		    constructor ? "init" : "fini");
		printf("\t.align 2\n");
		printf("\t.long %s\n", exname(sp->sname));
		printf("\t.popsection\n");
		constructor = destructor = 0;
	}
}

void
pass1_lastchance(struct interpass *ip)
{
}
