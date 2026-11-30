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
 * Pass 2 for the C33: frames, operands and the FDPIC data model.
 *
 * The frame, from the stack pointer on entry downwards:
 *
 *	incoming stack arguments	entry %sp + 4 ...
 *	return address			entry %sp
 *	%r0-%rN				pushn %rN
 *	automatics and spills		below the saved registers
 *	(padding to 16 bytes)
 *	saved %r15			%sp + outgoing, when a call needs it
 *	outgoing stack arguments	%sp ...
 *
 * The frame pointer is virtual: an offset from it is an argument when
 * positive and an automatic when negative, and adrput() turns either into
 * an offset from %sp. So %sp moves only in the prologue and epilogue, and
 * every frame access is an unsigned displacement from it.
 *
 * Data the file defines is reached from %r15 with doff_hi/doff_lo
 * relocations in two ext prefixes. Every other address -- extern data,
 * string literals, function descriptors -- comes from a pool word in .data
 * reached the same way.  myreader() rewrites the trees accordingly.
 */

#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "pass2.h"

char *rnames[] = {
	"%r0", "%r1", "%r2", "%r3", "%r4", "%r5", "%r6", "%r7",
	"%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15",
	"%sp", "%fp",
	"%r0", "%r1", "%r2", "%r4", "%r5", "%r6", "%r7", "%r8",
	"%r9", "%r10", "%r11", "%r12", "%r13",
};

/* The frame of the function being emitted, in bytes. */
static int savesize;	/* pushn %rN: 4 * (N + 1) */
static int pushn;	/* N, or -1 */
static int total;	/* entry %sp minus %sp in the body */
static int outsize;	/* outgoing stack arguments */
static int r15slot;	/* %sp offset of the saved %r15, or -1 */
static int needr15;	/* a call may enter another module */
static TWORD ftype;

static void shorten_begin(void);
static void shorten_end(void);

/*
 * Branch shortening.  gas does not relax branches, and a plain jrXX reaches
 * only -256..+254 bytes, so pass 2 prints the 4-byte sjrXX and sjp forms.
 * A function's text is collected here instead, each line given an upper
 * bound on its size, and a branch that reaches its target even with every
 * line between at its largest becomes the 2-byte form.
 */
static FILE *fnout;
static int fnstdout = -1;

static void
shorten_begin(void)
{
	fflush(stdout);
	/* Debug printouts go straight out, before a compiler error. */
	if (c2debug || e2debug || f2debug || o2debug || r2debug || x2debug)
		return;
	if ((fnout = tmpfile()) == NULL)
		return;
	fnstdout = dup(1);
	dup2(fileno(fnout), 1);
}

struct sline {
	char *text;
	int size;	/* upper bound, bytes */
	int label;	/* defines .L<label>, or -1 */
	int target;	/* branches to .L<label>, or -1 */
	int isshort;
};

/* The most the ext prefixes of an x- form can add for value v. */
static int
extsize(long long v, int sign, int bits)
{
	if (sign) {
		if (v >= -(1LL << (bits - 1)) && v < (1LL << (bits - 1)))
			return 0;
		if (v >= -(1LL << (bits + 12)) && v < (1LL << (bits + 12)))
			return 2;
	} else {
		if (v >= 0 && v < (1LL << bits))
			return 0;
		if (v >= 0 && v < (1LL << (bits + 13)))
			return 2;
	}
	return 4;
}

/* An upper bound on the bytes an instruction line assembles to. */
static int
linesize(char *l)
{
	char op[16], *a, *e;
	long long v;
	int n, sz;

	while (*l == ' ' || *l == '\t')
		l++;
	if (*l == '\0' || *l == ';' || *l == '#')
		return 0;
	if (*l == '.')
		return *l == '.' && strncmp(l, ".long", 5) == 0 ? 4 : 0;
	for (n = 0; *l && !isspace((unsigned char)*l) && n < 15; n++)
		op[n] = *l++;
	op[n] = 0;
	if (op[0] != 'x')
		return strcmp(op, "scall") == 0 || op[0] == 's' && op[1] == 'j' ?
		    4 : 2;
	/* The operand an ext prefix extends: the last number on the line. */
	a = strrchr(l, ',');
	a = a ? a + 1 : l;
	if ((e = strchr(a, '+')) != NULL && strchr(a, '[') != NULL)
		a = e + 1;
	while (*a == ' ' || *a == '[')
		a++;
	if (*a == '%' && strchr(a, ']') != NULL)
		return 2;	/* [%rN] with no displacement */
	v = strtoll(a, &e, 0);
	if (e == a)
		return 6;
	if (strncmp(op, "xsll", 4) == 0 || strncmp(op, "xsrl", 4) == 0 ||
	    strncmp(op, "xsra", 4) == 0 || strncmp(op, "xsla", 4) == 0 ||
	    strncmp(op, "xrl", 3) == 0 || strncmp(op, "xrr", 3) == 0)
		return v <= 0 ? 2 : 2 * (int)((v + 7) / 8);
	if (strchr(l, '[') != NULL) {
		/* [%sp+imm6] scales by the access size; [%rb] takes 13 bits per ext. */
		if (strstr(l, "%sp") != NULL) {
			sz = strstr(op, ".w") ? 4 : strstr(op, "h") ? 2 : 1;
			return 2 + (v % sz ? 4 : extsize(v / sz, 0, 6));
		}
		return 2 + (v == 0 ? 0 : v < 8192 ? 2 : 4);
	}
	if (strcmp(op, "xadd") == 0 || strcmp(op, "xsub") == 0)
		return 2 + extsize(v, 0, 6);
	return 2 + extsize(v, 1, 6);
}

static int
lablno(char *s)
{
	char *e;
	long n;

	if (strncmp(s, ".L", 2) != 0 || !isdigit((unsigned char)s[2]))
		return -1;
	n = strtol(s + 2, &e, 10);
	return (*e == ':' || *e == '\0' || *e == '\n') ? (int)n : -1;
}

static void
shorten_end(void)
{
	struct sline *ln = NULL;
	char *buf, *p, *q, *t;
	long len;
	int nl = 0, al = 0, i, j, changed, insec = 0, *addr, *labaddr, maxlab;

	if (fnout == NULL)
		return;
	fflush(stdout);
	dup2(fnstdout, 1);
	close(fnstdout);
	fnstdout = -1;
	len = ftell(fnout);
	rewind(fnout);
	buf = xmalloc(len + 1);
	if (fread(buf, 1, len, fnout) != (size_t)len)
		comperr("shorten_end: read");
	buf[len] = 0;
	fclose(fnout);
	fnout = NULL;

	maxlab = 0;
	for (p = buf; *p; p = q) {
		if ((q = strchr(p, '\n')) != NULL)
			*q++ = 0;
		else
			q = p + strlen(p);
		if (nl == al)
			ln = realloc(ln, (al = al * 2 + 64) * sizeof(*ln));
		ln[nl].text = p;
		ln[nl].label = ln[nl].target = -1;
		ln[nl].isshort = 0;
		ln[nl].size = 0;
		t = p;
		while (*t == '\t' || *t == ' ')
			t++;
		if (strncmp(t, ".pushsection", 12) == 0)
			insec++;
		else if (strncmp(t, ".popsection", 11) == 0)
			insec--;
		else if (insec == 0) {
			if ((ln[nl].label = lablno(t)) < 0) {
				ln[nl].size = linesize(t);
				if ((t[0] == 's' && t[1] == 'j') &&
				    (t = strchr(t, ' ')) != NULL)
					ln[nl].target = lablno(t + 1);
			}
		}
		if (ln[nl].label > maxlab)
			maxlab = ln[nl].label;
		if (ln[nl].target > maxlab)
			maxlab = ln[nl].target;
		nl++;
	}

	addr = xmalloc((nl + 1) * sizeof(int));
	labaddr = xmalloc((maxlab + 1) * sizeof(int));
	for (i = 0; i <= maxlab; i++)
		labaddr[i] = -1;
	for (i = 0; i < nl; i++)
		if (ln[i].target >= 0)
			ln[i].isshort = 1;
	do {
		int a = 0;

		for (i = 0; i < nl; i++) {
			addr[i] = a;
			if (ln[i].label >= 0)
				labaddr[ln[i].label] = a;
			a += ln[i].target >= 0 && ln[i].isshort ? 2 : ln[i].size;
		}
		changed = 0;
		for (i = 0; i < nl; i++) {
			int d;

			if (ln[i].target < 0 || !ln[i].isshort)
				continue;
			if (labaddr[ln[i].target] < 0) {
				ln[i].isshort = 0, changed = 1;
				continue;
			}
			d = labaddr[ln[i].target] - addr[i];
			if (d < -256 || d > 254)
				ln[i].isshort = 0, changed = 1;
		}
	} while (changed);

	for (i = 0; i < nl; i++) {
		p = ln[i].text;
		if (ln[i].target >= 0 && ln[i].isshort) {
			/* sjrXX -> jrXX, sjp -> jp */
			for (j = 0; p[j] == '\t' || p[j] == ' '; j++)
				putchar(p[j]);
			fputs(p + j + 1, stdout);
		} else
			fputs(p, stdout);
		putchar('\n');
	}
	free(ln);
	free(addr);
	free(labaddr);
	free(buf);
}

/* An offset from the virtual frame pointer as an offset from %sp. */
static int
fpoff(CONSZ off)
{
	if (off >= 0)
		return total + (int)off;
	return total - savesize + (int)off;
}

void
deflab(int label)
{
	printf(LABFMT ":\n", label);
}

void
prologue(struct interpass_prolog *ipp)
{
	int i, autos, sub, n;

	ftype = ipp->ipp_type;

	pushn = -1;
	for (i = 0; i < MAXREGS; i++) {
		if (!TESTBIT(p2env.p_regs, i))
			continue;
		if (i <= R3 && i > pushn)
			pushn = i;
		else if (i >= R0R1 && i <= R2R3 && PAIRHI(i) > pushn)
			pushn = PAIRHI(i);
	}
	savesize = 4 * (pushn + 1);
	autos = (p2maxautooff + 3) & ~3;

	n = savesize + autos + outsize + (needr15 ? 4 : 0);
	if (ipp->ipp_flags & IF_NOTLEAF) {
		/* Callees enter at 12 modulo 16 (ABI.md). */
		n = ((n + 4 + 15) & ~15) - 4;
	}
	total = n;
	r15slot = needr15 ? outsize : -1;

	shorten_begin();
	if (pushn >= 0)
		printf("\tpushn %s\n", rnames[pushn]);
	for (sub = total - savesize; sub > 0; sub -= n) {
		n = sub > 4092 ? 4092 : sub;
		printf("\tsub %%sp,%d\n", n / 4);
	}
	if (r15slot >= 0)
		printf("\txld.w [%%sp+%d],%%r15\n", r15slot);
}

void
eoftn(struct interpass_prolog *ipp)
{
	int add, n;

	if (ipp->ipp_ip.ip_lbl == 0)
		return; /* no code needs to be generated */

	for (add = total - savesize; add > 0; add -= n) {
		n = add > 4092 ? 4092 : add;
		printf("\tadd %%sp,%d\n", n / 4);
	}
	if (pushn >= 0)
		printf("\tpopn %s\n", rnames[pushn]);
	printf("\tret\n");
	shorten_end();
	printf("\t.size %s,.-%s\n", ipp->ipp_name, ipp->ipp_name);
}

/*
 * The opcode of an add, subtract or logical op: 'R' with a register
 * operand, 'I' with an immediate.
 */
void
hopcode(int f, int o)
{
	char *str;

	switch (o) {
	case PLUS: str = f == 'I' ? "xadd" : "add"; break;
	case MINUS: str = f == 'I' ? "xsub" : "sub"; break;
	case AND: str = f == 'I' ? "xand" : "and"; break;
	case OR: str = f == 'I' ? "xoor" : "or"; break;
	case ER: str = f == 'I' ? "xxor" : "xor"; break;
	default:
		comperr("hopcode2: %d", o);
		str = 0; /* XXX gcc */
	}
	printf("%s", str);
}

/*
 * Return type size in bytes. Used by R2REGS, arg 2 to offset().
 */
int
tlen(NODE *p)
{
	switch(p->n_type) {
	case CHAR:
	case UCHAR:
		return(1);
	case SHORT:
	case USHORT:
		return(SZSHORT/SZCHAR);
	case DOUBLE:
	case LDOUBLE:
		return(SZDOUBLE/SZCHAR);
	case INT:
	case UNSIGNED:
	case LONG:
	case ULONG:
	case FLOAT:
		return(SZINT/SZCHAR);
	case LONGLONG:
	case ULONGLONG:
		return SZLONGLONG/SZCHAR;
	default:
		if (!ISPTR(p->n_type))
			comperr("tlen type %d not pointer");
		return SZPOINT(p->n_type)/SZCHAR;
	}
}

/* Is p a memory operand off %r15 by a symbol's data offset? */
static int
isdoff(NODE *p)
{
	return p->n_op == OREG && regno(p) == R15 && p->n_name[0] != '\0';
}

/* The ext prefixes of a doff memory operand, plus off bytes. */
static void
doffpre(NODE *p, int off)
{
	CONSZ v = getlval(p) + off;

	if (v)
		printf("ext doff_hi(%s%+lld)\n\text doff_lo(%s%+lld)\n\t",
		    p->n_name, v, p->n_name, v);
	else
		printf("ext doff_hi(%s)\n\text doff_lo(%s)\n\t",
		    p->n_name, p->n_name);
}

/* Print the ext prefixes for whichever operand of p is a doff operand. */
static void
prefix(NODE *p, int off)
{
	NODE *q;

	q = getlr(p, 'L');
	if (isdoff(q)) {
		doffpre(q, off);
		return;
	}
	if (optype(p->n_op) == BITYPE) {
		q = getlr(p, 'R');
		if (isdoff(q))
			doffpre(q, off);
	}
}

/* Print ld.w rd,%sp plus off. */
static void
spaddr(char *rd, int off)
{
	printf("\tld.w %s,%%sp\n", rd);
	if (off)
		printf("\txadd %s,%d\n", rd, off);
}

/*
 * The address an OREG names, into register rd.
 */
static void
oregaddr(NODE *q, char *rd)
{
	int r = regno(q);

	if (r == FPREG) {
		spaddr(rd, fpoff(getlval(q)));
	} else if (r == SP) {
		spaddr(rd, (int)getlval(q));
	} else if (isdoff(q)) {
		printf("\t");
		doffpre(q, 0);
		printf("add %s,%%r15\n", rd);
	} else {
		if (strcmp(rnames[r], rd) != 0)
			printf("\tld.w %s,%s\n", rd, rnames[r]);
		if (getlval(q))
			printf("\txadd %s,%lld\n", rd, getlval(q));
	}
}

/*
 * Compare two 64-bit values and branch to the CBRANCH label when the
 * comparison holds.
 */
static void
twollcomp(NODE *p)
{
	int o = p->n_op;
	int s = getlab2();
	int e = p->n_label;
	int u = o >= ULE;
	char *hi_t, *hi_f, *lo;

	if (u)
		o -= ULE - LE;
	switch (o) {
	case EQ:
		expand(p, 0, "\tcmp UL,UR\n");
		printf("\tsjrne " LABFMT "\n", s);
		expand(p, 0, "\tcmp AL,AR\n");
		printf("\tsjreq " LABFMT "\n", e);
		break;
	case NE:
		expand(p, 0, "\tcmp UL,UR\n");
		printf("\tsjrne " LABFMT "\n", e);
		expand(p, 0, "\tcmp AL,AR\n");
		printf("\tsjrne " LABFMT "\n", e);
		break;
	default:
		if (o == LT || o == LE) {
			hi_t = u ? "sjrult" : "sjrlt";
			hi_f = u ? "sjrugt" : "sjrgt";
			lo = o == LT ? "sjrult" : "sjrule";
		} else {
			hi_t = u ? "sjrugt" : "sjrgt";
			hi_f = u ? "sjrult" : "sjrlt";
			lo = o == GT ? "sjrugt" : "sjruge";
		}
		expand(p, 0, "\tcmp UL,UR\n");
		printf("\t%s " LABFMT "\n", hi_t, e);
		printf("\t%s " LABFMT "\n", hi_f, s);
		expand(p, 0, "\tcmp AL,AR\n");
		printf("\t%s " LABFMT "\n", lo, e);
		break;
	}
	deflab(s);
}

/*
 * 64-bit shift by a constant, in place.
 */
static void
shiftop(NODE *p)
{
	NODE *r = p->n_right;
	char *lo = rnames[PAIRLO(regno(p->n_left))];
	char *hi = rnames[PAIRHI(regno(p->n_left))];
	char *tmp = rnames[DECRA(p->n_reg, 1)];
	int n = (int)getlval(r) & 63;

	if (n == 0)
		return;
	if (p->n_op == LS) {
		if (n >= 32) {
			printf("\tld.w %s,%s\n", hi, lo);
			if (n > 32)
				printf("\txsll %s,%d\n", hi, n - 32);
			printf("\tld.w %s,0\n", lo);
			return;
		}
		printf("\tld.w %s,%s\n", tmp, lo);
		printf("\txsrl %s,%d\n", tmp, 32 - n);
		printf("\txsll %s,%d\n", hi, n);
		printf("\tor %s,%s\n", hi, tmp);
		printf("\txsll %s,%d\n", lo, n);
		return;
	}
	if (n >= 32) {
		printf("\tld.w %s,%s\n", lo, hi);
		if (ISUNSIGNED(p->n_type)) {
			if (n > 32)
				printf("\txsrl %s,%d\n", lo, n - 32);
			printf("\tld.w %s,0\n", hi);
		} else {
			if (n > 32)
				printf("\txsra %s,%d\n", lo, n - 32);
			printf("\txsra %s,31\n", hi);
		}
		return;
	}
	printf("\tld.w %s,%s\n", tmp, hi);
	printf("\txsll %s,%d\n", tmp, 32 - n);
	printf("\txsrl %s,%d\n", lo, n);
	printf("\tor %s,%s\n", lo, tmp);
	printf("\t%s %s,%d\n", ISUNSIGNED(p->n_type) ? "xsrl" : "xsra", hi, n);
}

/*
 * Structure assignment: copy from the address in the right operand to
 * the memory the left operand names, with three scratch registers.
 */
static void
stasg(NODE *p)
{
	struct attr *ap = attr_find(p->n_ap, ATTR_P2STRUCT);
	int sz = ap->iarg(0), al = ap->iarg(1);
	char *dst = rnames[DECRA(p->n_reg, 1)];
	char *src = rnames[DECRA(p->n_reg, 2)];
	char *tmp = rnames[DECRA(p->n_reg, 3)];
	char *ld, *st;
	int step, n, lab;

	oregaddr(p->n_left, dst);
	printf("\tld.w %s,%s\n", src, rnames[regno(p->n_right)]);
	step = al >= 4 ? 4 : al >= 2 ? 2 : 1;
	ld = step == 4 ? "ld.w" : step == 2 ? "ld.uh" : "ld.ub";
	st = step == 4 ? "ld.w" : step == 2 ? "ld.h" : "ld.b";
	n = sz / step;
	if (n > 8) {
		/*
		 * A loop over all but the remainder, counting in %alr:
		 * every register the copy may use is spoken for.
		 */
		lab = getlab2();
		printf("\txld.w %s,%d\n", tmp, n);
		printf("\tld.w %%alr,%s\n", tmp);
		deflab(lab);
		printf("\t%s %s,[%s]+\n", ld, tmp, src);
		printf("\t%s [%s]+,%s\n", st, dst, tmp);
		printf("\tld.w %s,%%alr\n", tmp);
		printf("\tsub %s,1\n", tmp);
		printf("\tld.w %%alr,%s\n", tmp);
		printf("\tcmp %s,0\n", tmp);
		printf("\tsjrne " LABFMT "\n", lab);
		n = 0;
	}
	for (; n > 0; n--) {
		printf("\t%s %s,[%s]+\n", ld, tmp, src);
		printf("\t%s [%s]+,%s\n", st, dst, tmp);
	}
	for (n = sz % step; n > 0; n--) {
		printf("\tld.ub %s,[%s]+\n", tmp, src);
		printf("\tld.b [%s]+,%s\n", dst, tmp);
	}
}

/* Move a register pair, in the order that does not clobber the source. */
static void
pairmove(int d, int s)
{
	if (d == s)
		return;
	if (PAIRLO(d) == PAIRHI(s)) {
		printf("\tld.w %s,%s\n", rnames[PAIRHI(d)], rnames[PAIRHI(s)]);
		printf("\tld.w %s,%s\n", rnames[PAIRLO(d)], rnames[PAIRLO(s)]);
	} else {
		printf("\tld.w %s,%s\n", rnames[PAIRLO(d)], rnames[PAIRLO(s)]);
		printf("\tld.w %s,%s\n", rnames[PAIRHI(d)], rnames[PAIRHI(s)]);
	}
}

/* Load a register pair from memory without clobbering the base. */
static void
pairload(NODE *p, int d)
{
	NODE *q;

	switch (optype(p->n_op)) {
	case LTYPE: q = p; break;
	case UTYPE: q = p->n_left; break;
	default: q = p->n_right; break;
	}
	if (q->n_op == OREG && regno(q) == PAIRLO(d)) {
		printf("\t");
		prefix(p, 4);
		printf("xld.w %s,", rnames[PAIRHI(d)]);
		upput(q, SZINT);
		printf("\n\t");
		prefix(p, 0);
		printf("xld.w %s,", rnames[PAIRLO(d)]);
		adrput(stdout, q);
		printf("\n");
		return;
	}
	printf("\t");
	prefix(p, 0);
	printf("xld.w %s,", rnames[PAIRLO(d)]);
	adrput(stdout, q);
	printf("\n\t");
	prefix(p, 4);
	printf("xld.w %s,", rnames[PAIRHI(d)]);
	upput(q, SZINT);
	printf("\n");
}

/* Add or subtract a constant: xadd for a positive amount, xsub otherwise. */
static void
addconst(NODE *p)
{
	CONSZ v = getlval(p->n_right);

	if (p->n_op == MINUS)
		v = -v;
	v = (int)v;
	if (v >= 0)
		expand(p, 0, "\txadd AL,");
	else
		expand(p, 0, "\txsub AL,"), v = -v;
	printf("%lld\n", v);
}

/* What follows a call: %r15 back, and a structure result in memory. */
static void
callend(NODE *p)
{
	NODE *l = p->n_left;
	struct attr *ap;
	int off;

	if (l->n_op != ICON || (ap = attr_find(l->n_ap, ATTR_C33_SYM)) == NULL ||
	    ap->iarg(0) != C33_LOCALFN)
		printf("\txld.w %%r15,[%%sp+%d]\n", r15slot);
	if ((p->n_op == STCALL || p->n_op == USTCALL) &&
	    (ap = attr_find(p->n_ap, ATTR_C33_STRET)) != NULL) {
		off = fpoff(ap->iarg(0));
		printf("\txld.w [%%sp+%d],%%r4\n", off);
		printf("\txld.w [%%sp+%d],%%r5\n", off + 4);
		spaddr("%r4", off);
	}
}

void
zzzcode(NODE *p, int c)
{
	NODE *l;

	switch (c) {
	case 'P': /* ext prefixes of a doff operand */
		prefix(p, 0);
		break;

	case 'p': /* the same, for the upper word */
		prefix(p, 4);
		break;

	case 'C': /* after a call */
		callend(p);
		break;

	case 'F': /* a direct call's target */
		l = p->n_left;
		printf("%s", l->n_name);
		if (getlval(l))
			printf("%+lld", getlval(l));
		break;

	case 'D': /* 64-bit comparison */
		twollcomp(p);
		break;

	case 'O': /* 64-bit shift by a constant */
		shiftop(p);
		break;

	case 'Q': /* structure copy */
		stasg(p);
		break;

	case 'M': /* register pair move: AL = AR */
		pairmove(regno(getlr(p, 'L')), regno(getlr(p, 'R')));
		break;

	case 'm': /* register pair move: A1 = AL */
		pairmove(DECRA(p->n_reg, 1), regno(getlr(p, 'L')));
		break;

	case 'L': /* register pair load: AL = memory AR */
		pairload(p, regno(getlr(p, 'L')));
		break;

	case 'l': /* register pair load: A1 = memory */
		pairload(p, DECRA(p->n_reg, 1));
		break;

	case 'K': /* add or subtract a constant */
		addconst(p);
		break;

	case 'A': /* address of a frame or outgoing-argument slot */
		{
			CONSZ off = 0;

			l = getlr(p, 'L');
			if (optype(p->n_op) == BITYPE) {
				off = getlval(p->n_right);
				if (p->n_op == MINUS)
					off = -off;
			}
			if (regno(l) == FPREG || regno(l) == SP) {
				spaddr(rnames[DECRA(p->n_reg, 1)],
				    regno(l) == FPREG ? fpoff(off) : (int)off);
			} else {
				/* The base already went to a register. */
				printf("\tld.w %s,%s\n",
				    rnames[DECRA(p->n_reg, 1)], rnames[regno(l)]);
				if (off)
					printf("\txadd %s,%lld\n",
					    rnames[DECRA(p->n_reg, 1)], off);
			}
		}
		break;

	case 'E': /* address of data off %r15 */
		l = p->n_right;
		printf("\t");
		if (getlval(l))
			printf("ext doff_hi(%s%+lld)\n\text doff_lo(%s%+lld)\n",
			    l->n_name, getlval(l), l->n_name, getlval(l));
		else
			printf("ext doff_hi(%s)\n\text doff_lo(%s)\n",
			    l->n_name, l->n_name);
		printf("\tadd %s,%%r15\n", rnames[DECRA(p->n_reg, 1)]);
		break;

	case 'X': /* extend a char or short result in place */
		l = getlr(p, 'L');
		printf("\t%s %s,%s\n", p->n_type == CHAR ? "ld.b" :
		    p->n_type == UCHAR ? "ld.ub" : p->n_type == SHORT ?
		    "ld.h" : "ld.uh", rnames[regno(l)], rnames[regno(l)]);
		break;

	default:
		comperr("zzzcode %c", c);
	}
}

int
rewfld(NODE *p)
{
	return(1);
}

int
flshape(NODE *p)
{
	int o = p->n_op;

	if (o == OREG || o == REG)
		return SRDIR;
	if (o == UMUL && shumul(p->n_left, SOREG))
		return SROREG;
	return SRREG;
}

int
shtemp(NODE *p)
{
	return 0;
}

void
adrcon(CONSZ val)
{
	printf(CONFMT, val);
}

void
conput(FILE *fp, NODE *p)
{
	switch (p->n_op) {
	case ICON:
		/* Only the debug printouts see a named one. */
		if (p->n_name[0] != '\0') {
			fprintf(fp, "%s", p->n_name);
			if (getlval(p))
				fprintf(fp, "%+lld", getlval(p));
			return;
		}
		if (szty(p->n_type) == 2)
			fprintf(fp, CONFMT, getlval(p));
		else
			fprintf(fp, "%d", (int)getlval(p));
		return;
	default:
		comperr("illegal conput, p %p", p);
	}
}

void
insput(NODE *p)
{
	comperr("insput");
}

/*
 * Write out the upper address, like the upper register of a 2-register
 * reference, or the next memory location.
 */
void
upput(NODE *p, int size)
{
	size /= SZCHAR;
	switch (p->n_op) {
	case REG:
		fprintf(stdout, "%s", rnames[PAIRHI(regno(p))]);
		break;
	case OREG:
		setlval(p, getlval(p) + size);
		adrput(stdout, p);
		setlval(p, getlval(p) - size);
		break;
	case ICON:
		fprintf(stdout, "%d", (int)((U_CONSZ)getlval(p) >> 32));
		break;
	default:
		comperr("upput bad op %d size %d", p->n_op, size);
	}
}

void
adrput(FILE *io, NODE *p)
{
	int r, off;

	if (p->n_op == FLD)
		p = p->n_left;

	switch (p->n_op) {
	case OREG:
		r = regno(p);
		if (r == FPREG) {
			fprintf(io, "[%%sp+%d]", fpoff(getlval(p)));
			return;
		}
		if (r == R15 && p->n_name[0] != '\0') {
			/* The doff is in the ext prefixes. */
			fprintf(io, "[%%r15]");
			return;
		}
		off = (int)getlval(p);
		if (r == SP)
			fprintf(io, "[%%sp+%d]", off);
		else if (off)
			fprintf(io, "[%s+%d]", rnames[r], off);
		else
			fprintf(io, "[%s]", rnames[r]);
		return;

	case ICON:
		if (szty(p->n_type) == 2)
			fprintf(io, "%d", (int)getlval(p));
		else
			conput(io, p);
		return;

	case REG:
		r = regno(p);
		if (r >= R0R1)
			r = PAIRLO(r);
		fprintf(io, "%s", rnames[r]);
		return;

	default:
		comperr("illegal address, op %d, node %p", p->n_op, p);
		return;
	}
}

/*
 * These mnemonics match the order of the preprocessor decls
 * EQ, NE, LE, LT, GE, GT, ULE, ULT, UGE, UGT
 */
static char *ccbranches[] = {
	"sjreq", "sjrne", "sjrle", "sjrlt", "sjrge", "sjrgt",
	"sjrule", "sjrult", "sjruge", "sjrugt",
};

void
cbgen(int o, int lab)
{
	if (o < EQ || o > UGT)
		comperr("bad conditional branch: %s", opst[o]);
	printf("\t%s " LABFMT "\n", ccbranches[o-EQ], lab);
}

/*
 * The FDPIC data model. A pool word holds an address the program's
 * startup code or ld.so relocates: a symbol plus an offset, or a function's
 * descriptor. One word per address and file.
 */
struct pool {
	struct pool *next;
	char *name;
	CONSZ off;
	int fn;
	int lab;
};
static struct pool *pools;
static int npool;

static char *
poolname(char *name, CONSZ off, int fn)
{
	struct pool *pl;
	char *s;

	for (pl = pools; pl; pl = pl->next)
		if (pl->off == off && pl->fn == fn &&
		    strcmp(pl->name, name) == 0)
			break;
	if (pl == NULL) {
		pl = xmalloc(sizeof(struct pool));
		pl->name = xstrdup(name);
		pl->off = off;
		pl->fn = fn;
		pl->lab = ++npool;
		pl->next = pools;
		pools = pl;
		printf("\t.pushsection .data\n\t.align 2\n");
		printf(".LP%d:\n", pl->lab);
		if (fn)
			printf("\t.long funcdesc(%s)\n", name);
		else if (off)
			printf("\t.long %s%+lld\n", name, off);
		else
			printf("\t.long %s\n", name);
		printf("\t.popsection\n");
	}
	s = tmpalloc(16);
	snprintf(s, 16, ".LP%d", pl->lab);
	return s;
}

static int
symkind(NODE *p)
{
	struct attr *ap = attr_find(p->n_ap, ATTR_C33_SYM);

	return ap ? ap->iarg(0) : C33_OTHER;
}

/* Make p an OREG off %r15 at symbol name plus off. */
static void
mkdoff(NODE *p, char *name, CONSZ off)
{
	p->n_op = OREG;
	regno(p) = R15;
	p->n_name = name;
	setlval(p, off);
}

/*
 * Rewrite named constants and NAMEs for the FDPIC data model.  isfn says p
 * is a call's target, which stays a named constant.
 */
static void
fdpic(NODE *p, int isfn)
{
	NODE *q;
	int k, o = p->n_op;

	if (callop(o)) {
		if (p->n_left->n_op == ICON && p->n_left->n_name[0] != '\0')
			fdpic(p->n_left, 1);
		else
			fdpic(p->n_left, 0);
		if (optype(o) == BITYPE)
			fdpic(p->n_right, 0);
		return;
	}
	if (optype(o) == BITYPE)
		fdpic(p->n_right, 0);
	if (optype(o) != LTYPE) {
		fdpic(p->n_left, 0);
		return;
	}

	if (o == NAME) {
		k = symkind(p);
		if (k == C33_LOCALDATA) {
			mkdoff(p, p->n_name, getlval(p));
			return;
		}
		/* *(pool word) */
		q = talloc();
		*q = *p;
		mkdoff(q, poolname(p->n_name, getlval(p), 0), 0);
		q->n_type = INCREF(p->n_type);
		p->n_op = UMUL;
		p->n_left = q;
		return;
	}
	if (o != ICON || p->n_name[0] == '\0' || isfn)
		return;
	k = symkind(p);
	if (k == C33_LOCALDATA) {
		/* %r15 + doff, see ZE */
		q = talloc();
		*q = *p;
		p->n_op = PLUS;
		p->n_right = q;
		p->n_left = mklnode(REG, 0, R15, p->n_type);
		return;
	}
	mkdoff(p, poolname(p->n_name, getlval(p),
	    k == C33_LOCALFN || k == C33_EXTFN), 0);
}

/* Outgoing argument stores reach this far above %sp. */
static void
outargs(NODE *p, void *arg)
{
	NODE *l, *b;
	struct attr *ap;
	int off, sz;

	if (p->n_op != ASSIGN && p->n_op != STASG)
		return;
	l = p->n_left;
	if (l->n_op != UMUL && l->n_op != OREG)
		return;
	if (l->n_op == OREG) {
		if (regno(l) != SP)
			return;
		off = (int)getlval(l);
	} else {
		b = l->n_left;
		if (b->n_op == REG && regno(b) == SP)
			off = 0;
		else if (b->n_op == PLUS && b->n_left->n_op == REG &&
		    regno(b->n_left) == SP && b->n_right->n_op == ICON)
			off = (int)getlval(b->n_right);
		else
			return;
	}
	if (p->n_op == STASG) {
		ap = attr_find(p->n_ap, ATTR_P2STRUCT);
		sz = ap->iarg(0);
	} else
		sz = szty(p->n_type) * 4;
	sz = (sz + 3) & ~3;
	if (off + sz > outsize)
		outsize = off + sz;
}

/* Does a call reach outside this file's static functions? */
static void
r15calls(NODE *p, void *arg)
{
	NODE *l;
	struct attr *ap;

	if (!callop(p->n_op))
		return;
	l = p->n_left;
	if (l->n_op == ICON && (ap = attr_find(l->n_ap, ATTR_C33_SYM)) &&
	    ap->iarg(0) == C33_LOCALFN)
		return;
	needr15 = 1;
}

void
myreader(struct interpass *ipole)
{
	struct interpass *ip;

	outsize = 0;
	needr15 = 0;
	DLIST_FOREACH(ip, ipole, qelem) {
		if (ip->type != IP_NODE)
			continue;
		walkf(ip->ip_node, outargs, 0);
		walkf(ip->ip_node, r15calls, 0);
		fdpic(ip->ip_node, 0);
	}
	if (x2debug)
		printip(ipole);
}

void
mycanon(NODE *p)
{
}

void
myoptim(struct interpass *ipp)
{
}

/*
 * Register move: move contents of register 's' to register 'd'.
 */
void
rmove(int s, int d, TWORD t)
{
	if (szty(t) == 2) {
		pairmove(d, s);
		return;
	}
	printf("\tld.w %s,%s\n", rnames[d], rnames[s]);
}

/*
 * Can we assign a register from class 'c', given the set
 * of number of assigned registers in each class 'r'.
 *
 * 15 CLASSA registers (%r0-%r14) and 10 CLASSB pairs of the call-clobbered
 * ones; a pair needs two adjacent free registers, so stay well short of
 * the arithmetic limit.
 */
int
COLORMAP(int c, int *r)
{
	int num = r[CLASSA] + 2 * r[CLASSB];

	switch (c) {
	case CLASSA:
		return num < 15;
	case CLASSB:
		return num < 9;
	}
	comperr("colormap");
	return 0;
}

/*
 * Return a class suitable for a specific type.
 */
int
gclass(TWORD t)
{
	if (szty(t) == 2)
		return CLASSB;
	return CLASSA;
}

int
retreg(int t)
{
	if (gclass(t) == CLASSB)
		return R4R5;
	return R4;
}

void
lastcall(NODE *p)
{
	p->n_qual = 0;
}

/*
 * Special shapes.
 */
int
special(NODE *p, int shape)
{
	int o = p->n_op;
	CONSZ v;

	switch (shape) {
	case SNCON:
		if (o == ICON && p->n_name[0] == '\0')
			return SRDIR;
		break;
	case SCON6:
		if (o != ICON || p->n_name[0] != '\0')
			break;
		v = getlval(p);
		if (v >= -32 && v < 32)
			return SRDIR;
		break;
	case SDP:
		if (o == REG && regno(p) == R15)
			return SRDIR;
		break;
	case SFRAME:
		if (o == REG && (regno(p) == FPREG || regno(p) == SP))
			return SRDIR;
		break;
	case SDOFF:
		if (o == ICON && p->n_name[0] != '\0')
			return SRDIR;
		break;
	case SFUNC:
		if (o == ICON && p->n_name[0] != '\0')
			return SRDIR;
		break;
	}
	return SRNOPE;
}

void
mflags(char *str)
{
	fprintf(stderr, "unknown m option '%s'\n", str);
	exit(1);
}

int
features(int mask)
{
	return 0;
}

int
myxasm(struct interpass *ip, NODE *p)
{
	return 0;
}

int
fldexpand(NODE *p, int cookie, char **cp)
{
	comperr("fldexpand");
	return 1;
}
