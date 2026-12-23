# Fill every A0 and DSTRAM word before reading any back, then exercise
# partial writes and fetch the same code from both memory banks.
	.text
	.global _start
	.balign 4
_start:
	xld.w	%r10,0x55aaccff
	.macro fill first,end
	xld.w	%r6,\first
	xld.w	%r7,\end
1:	ld.w	%r4,%r6
	xor	%r4,%r10
	ld.w	[%r6]+,%r4
	cmp	%r6,%r7
	jrult	1b
	.endm
	.macro verify first,end
	xld.w	%r6,\first
	xld.w	%r7,\end
1:	ld.w	%r4,[%r6]
	xor	%r4,%r10
	cmp	%r4,%r6
	jrne	failed
	add	%r6,4
	cmp	%r6,%r7
	jrult	1b
	.endm
	fill	0,0x5000
	fill	0x84000,0x84800
	verify	0,0x5000
	verify	0x84000,0x84800

	# Consecutive stores, then a load using the occupied RAM port.
	xld.w	%r6,0x4800
	xld.w	%r4,0x89abcdef
	ld.w	[%r6],%r10
	ld.w	[%r6],%r4
	ld.w	%r5,[%r6]
	cmp	%r4,%r5
	jrne	failed

	.macro partial addr
	xld.w	%r6,\addr
	xld.w	%r4,0x11223344
	ld.w	[%r6],%r4
	add	%r6,1
	xld.w	%r4,0xabcd
	ld.b	[%r6]+,%r4
	ld.h	[%r6],%r4
	sub	%r6,2
	ld.w	%r5,[%r6]
	xld.w	%r4,0xabcdcd44
	cmp	%r4,%r5
	jrne	failed
	.endm
	partial 0x4ffc
	partial 0x847fc

	xld.w	%r6,code
	ld.w	%r7,[%r6]
	.macro execute addr
	xld.w	%r6,\addr
	ld.w	[%r6],%r7
	xld.w	%r12,1f
	ld.w	%r4,0
	jp	%r6
1:	cmp	%r4,13
	jrne	failed
	.endm
	execute 0x4000
	execute 0x84000

	# Only the success path writes the guest power-off register.
	xld.w	%r6,0x00410000
	xld.w	%r4,0x5555
	ld.w	[%r6],%r4
failed:
	jp	failed
	.balign 4
code:
	ld.w	%r4,13
	jp	%r12
