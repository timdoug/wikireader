/* With a mask to save, setjmp returns here once or twice.
 * Keep our return PC in __fl, the original %r0 in __ss[2] and libc's
 * %r15 in __ss[3]. The kernel's mask takes __ss[0] and __ss[1].
 * DW_CFA_expression uses a signed LEB128 offset after DW_OP_bregN. */
#ifdef __c33mmu__
#define FL 88
#define SAVED(reg, base, off) .cfi_escape 0x10, reg, 3, base, 128+(off), 0
#else
#define FL 24
#define SAVED(reg, base, off) .cfi_escape 0x10, reg, 2, base, off
#endif
#define R0_SLOT (FL+12)
#define DP_SLOT (FL+16)

	.cfi_sections .debug_frame
	.text
	.global sigsetjmp
	.global __sigsetjmp
	.type sigsetjmp,@function
	.type __sigsetjmp,@function
	.hidden ___setjmp
	.hidden __sigsetjmp_tail
	.align 1
sigsetjmp:
__sigsetjmp:
	.cfi_startproc
	cmp	%r7,0
	xjreq	___setjmp
	pop	%r4
	.cfi_adjust_cfa_offset -4
	.cfi_register 22, %r4
	xld.w	[%r6+FL],%r4
	xld.w	[%r6+R0_SLOT],%r0
	xld.w	[%r6+DP_SLOT],%r15
	ld.w	%r0,%r6
	/* %r0 holds env across both returns from ___setjmp. */
	SAVED(22, 0x70, FL)
	SAVED(0, 0x70, R0_SLOT)
	xcall	___setjmp
	ld.w	%r7,%r4
	ld.w	%r6,%r0
	xld.w	%r15,[%r6+DP_SLOT]
	/* Use env in %r6 after restoring the caller's %r0. */
	SAVED(22, 0x76, FL)
	xld.w	%r0,[%r6+R0_SLOT]
	.cfi_restore %r0
	xld.w	%r4,[%r6+FL]
	.cfi_register 22, %r4
	push	%r4
	.cfi_adjust_cfa_offset 4
	.cfi_restore 22
	xjp	__sigsetjmp_tail
	.cfi_endproc
	.size sigsetjmp,.-sigsetjmp
