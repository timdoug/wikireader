	.cfi_sections .debug_frame
	.text
	.global __strchrnul
	.hidden __strchrnul
	.global __c33_find
	.hidden __c33_find
	.weak strchrnul
	.type __strchrnul,@function
	.type __c33_find,@function
	.type strchrnul,@function
	.balign 4
__strchrnul:
strchrnul:
	.cfi_startproc
	ld.w	%r8,0
__c33_find:
/* r8 is zero when the terminator is an acceptable result. */
	ld.ub	%r7,%r7
#ifdef __c33mmu__
/* A byte of min(x, x ^ c) is zero for c and for the terminator.
 * Aligned loads stay in the page of the string. */
	ld.w	%r5,%r6
	and	%r5,15
	sub	%r6,%r5
	vxor	%v0,%v0,%v0
	vdup.b	%v2,%r7
	vld.q	%v1,[%r6]+16
	vxor	%v3,%v1,%v2
	vmin.b	%v1,%v1,%v3
	vceq.b	%v1,%v1,%v0
	vmsk.b	%r4,%v1
	srl	%r4,%r5
	sll	%r4,%r5
	cmp	%r4,0
	jrne	2f
	.balign 4
1:	vld.q	%v1,[%r6]+16
	vxor	%v3,%v1,%v2
	vmin.b	%v1,%v1,%v3
	vceq.b	%v1,%v1,%v0
	vmsk.b	%r4,%v1
	cmp	%r4,0
	jreq	1b
2:	ctz.w	%r4
	sub	%r6,16
	add	%r4,%r6
	cmp	%r8,0
	jreq	3f
	ld.ub	%r5,[%r4]
	cmp	%r5,%r7
	jreq	3f
	ld.w	%r4,0
3:	ret
#else
/* Handle short fields before setting up the word masks and product. */
	.rept	8
	ld.ub	%r5,[%r6]+
	cmp	%r5,0
	jreq.d	.Lzero
	cmp	%r5,%r7
	jreq	.Lfound
	.endr
	ld.w	%r4,%r6
	and	%r4,3
	jreq	.Laligned
.Lbytes:
	ld.ub	%r5,[%r6]+
	cmp	%r5,0
	jreq.d	.Lzero
	cmp	%r5,%r7
	jreq	.Lfound
	add	%r4,1
	cmp	%r4,4
	jrne	.Lbytes
.Laligned:
	xld.w	%r9,0x01010101
	mlt.w	%r7,%r9
	xld.w	%r12,0x80808080
	ld.w	%r10,%alr
	.balign 4
.Lwords:
/* Test (x - 0x01010101) & ~x for high bits on the original word
 * and the word XORed with four copies of the search character.
 * Aligned reads stay in the page. Check the final word in byte
 * order so a match after the terminator can't win. */
	ld.w	%r4,[%r6]+
	ld.w	%r5,%r4
	sub	%r5,%r9
	not	%r11,%r4
	and	%r5,%r11
	xor	%r4,%r10
	ld.w	%r11,%r4
	sub	%r11,%r9
	not	%r4,%r4
	and	%r4,%r11
	or	%r5,%r4
	and	%r5,%r12
	jreq	.Lwords
	sub	%r6,4
.Ltail:
	ld.ub	%r5,[%r6]+
	cmp	%r5,0
	jreq.d	.Lzero
	cmp	%r5,%r7
	jrne	.Ltail
.Lfound:
	ld.w	%r4,%r6
	sub	%r4,1
	ret
.Lzero:
	cmp	%r8,0
	jreq	.Lfound
	ld.w	%r4,0
	ret
#endif
	.cfi_endproc
	.size __strchrnul,.-__strchrnul
	.size __c33_find,.-__c33_find
	.size strchrnul,.-strchrnul
