/* A caller restores its own %r15 after either return from setjmp. */
	.cfi_sections .debug_frame
	.text
	.global ___setjmp
	.hidden ___setjmp
	.global __setjmp
	.global _setjmp
	.global setjmp
	.type __setjmp,@function
	.type _setjmp,@function
	.type setjmp,@function
	.align 1
___setjmp:
__setjmp:
_setjmp:
setjmp:
	.cfi_startproc
	ld.w	[%r6],%r0
	xld.w	[%r6+4],%r1
	xld.w	[%r6+8],%r2
	xld.w	[%r6+12],%r3
	ld.w	%r4,%sp
	add	%r4,4
	xld.w	[%r6+16],%r4
	ld.w	%r4,[%sp]
	xld.w	[%r6+20],%r4
#ifdef __c33mmu__
	vst.q	[%r6+24],%v8
	vst.q	[%r6+40],%v9
	vst.q	[%r6+56],%v10
	vst.q	[%r6+72],%v11
#endif
	ld.w	%r4,0
	ret
	.cfi_endproc
	.size setjmp,.-setjmp
