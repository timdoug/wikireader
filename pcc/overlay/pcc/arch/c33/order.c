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
 * Machine-dependent code-generation strategy (pass 2) for the C33.
 */

#include <assert.h>
#include <string.h>

#include "pass2.h"

/*
 * Can an OREG have this offset? A memory operand is a register plus an
 * unsigned displacement of up to 26 bits. The frame pointer is %sp plus a
 * fixed amount, rewritten in local2.c, so any of its offsets will do, and
 * so will any offset from a symbol off %r15.
 */
int
notoff(TWORD ty, int r, CONSZ off, char *cp)
{
	if (r == FPREG)
		return 0;
	if (cp && cp[0])
		return r != R15;
	return off < 0 || off >= (1 << 26);
}

/*
 * Generate instructions for an OREG.
 */
void
offstar(NODE *p, int shape)
{
	NODE *r;

	if (isreg(p))
		return; /* Is already OREG */

	r = p->n_right;
	if ((p->n_op == PLUS || p->n_op == MINUS) &&
	    r->n_op == ICON && r->n_name[0] == '\0') {
		CONSZ off = p->n_op == MINUS ? -getlval(r) : getlval(r);

		/* Only an unsigned displacement fits, except off the frame. */
		if ((off >= 0 && off < (1 << 26)) ||
		    (p->n_left->n_op == REG && regno(p->n_left) == FPREG)) {
			if (isreg(p->n_left) == 0)
				(void)geninsn(p->n_left, INAREG);
			/* Converted in ormake() */
			return;
		}
	}
	(void)geninsn(p, INAREG);
}

/*
 * Unable to convert to OREG (notoff() returned failure). Output
 * suitable instructions to replace OREG.
 */
void
myormake(NODE *q)
{
	NODE *p;

	p = q->n_left;
	if (p->n_op == REG) {
		q->n_op = OREG;
		setlval(q, getlval(p));
		q->n_rval = p->n_rval;
		tfree(p);
	} else if (p->n_op == PLUS || p->n_op == MINUS) {
		/* An offset no OREG holds: the address into a register. */
		(void)geninsn(p, INAREG);
	}
}

/*
 * Check to if the UMUL node can be converted into an OREG.
 */
int
shumul(NODE *p, int shape)
{
	if (shape & SOREG)
		return SROREG;
	return SRNOPE;
}

int
setbin(NODE *p)
{
	return 0;
}

int
setasg(NODE *p, int cookie)
{
	return 0;
}

int
setuni(NODE *p, int cookie)
{
	return 0;
}

int
setorder(NODE *p)
{
	return 0;
}

/*
 * The argument registers a call reads, from its argument list.
 */
int *
livecall(NODE *p)
{
	static int r[2 * NARGREGS + 2];
	NODE *q;
	int cr = 0;

	if (optype(p->n_op) != BITYPE)
		return r[0] = -1, r;

	for (q = p->n_right; q->n_op == CM; q = q->n_left) {
		if (q->n_right->n_op == ASSIGN &&
		    q->n_right->n_left->n_op == REG && cr < 2 * NARGREGS)
			r[cr++] = regno(q->n_right->n_left);
	}
	if (q->n_op == ASSIGN && q->n_left->n_op == REG && cr < 2 * NARGREGS)
		r[cr++] = regno(q->n_left);
	r[cr++] = -1;
	return r;
}

int
acceptable(struct optab *op)
{
	return 1;
}
