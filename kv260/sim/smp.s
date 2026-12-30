# Run with the MMU personality enabled on a 2- or 4-core machine.
# All CPUs start here. Only CPU0 can reach the power-off store.
	.text
	.global _start
	.balign 4
_start:
	.short	0xa4c8   /* ld.w %r8,%cpuid */
	sll	%r8,16
	srl	%r8,16
	xld.w	%r9,0x00c00100
	ld.w	%r10,[%r9]
	xld.w	%r4,0x534d5000
	sub	%r10,%r4
	cmp	%r10,2
	jreq	1f
	cmp	%r10,4
	xjrne	failed
1:	cmp	%r8,%r10
	xjruge	failed
	# With IE clear the local timer wakes HALT without taking a trap.
	xld.w	%r12,0x00c00140
	ld.w	%r4,%r8
	sll	%r4,2
	add	%r12,%r4
	ld.w	%r4,4
	ld.w	[%r12],%r4
	halt
	ld.w	%r4,[%r12]
	cmp	%r4,0
	xjrne	failed
	ld.w	[%r12],%r4
	xld.w	%r5,count
	xld.w	%r6,go
	xld.w	%r7,done
	ld.w	%r4,%r8
	sll	%r4,2
	add	%r7,%r4
	cmp	%r8,0
	jrne	secondary

	# Start CPU1..N-1 through their reset vector words.
	add	%r9,20
	ld.w	%r4,1
	xld.w	%r11,_start
1:	ld.w	[%r9]+,%r11
	add	%r4,1
	cmp	%r4,%r10
	jrult	1b

	# A local ordinary store doesn't break the reservation.
	.short	0xaf54
	ld.w	%r11,7
	ld.b	[%r5],%r11
	.short	0x0554
	xjrne	failed

	# CPU1 writes the line after our LL. Even if our local copy was
	# warm, the SC must fail and a plain load must see its new data.
	.short	0xaf54   /* ll.w %r4,[%r5] */
	ld.w	%r11,1
	ld.w	[%r6],%r11
1:	ld.w	%r11,[%r6]
	cmp	%r11,2
	jrne	1b
	.short	0x0554   /* sc.w [%r5],%r4 */
	xjreq	failed
	ld.w	%r4,[%r5]
	cmp	%r4,7
	xjrne	failed
	ld.w	%r4,0
	ld.w	[%r5],%r4
	ld.w	%r4,3
	ld.w	[%r6],%r4
	jp	race

secondary:
	cmp	%r8,1
	jrne	wait
1:	ld.w	%r4,[%r6]
	cmp	%r4,1
	jrne	1b
	ld.w	%r4,7
	ld.b	[%r5],%r4
	ld.w	%r4,2
	ld.w	[%r6],%r4
wait:
	ld.w	%r4,[%r6]
	cmp	%r4,3
	jrne	wait

race:
	# Convert eight pixels over the input's second line. Each CPU
	# supplies its own red component and must get its own result.
	ld.w	%r13,%r10
	xld.w	%r10,colors
	ld.w	%r4,%r8
	sll	%r4,5
	add	%r10,%r4
	ld.w	%r4,%r8
	sll	%r4,19
	ld.w	[%r10],%r4
	ld.w	%r9,16
	.short	0x02a9   /* copy565.w, base r10 and displacement r9 */
	sub	%r10,16
	ld.w	%r11,[%r10]
	srl	%r4,8
	xor	%r11,%r4
	xld.w	%r4,0x07e00000
	cmp	%r11,%r4
	xjrne	failed
	xld.w	%r11,[%r10+12]
	xld.w	%r4,0x001ff800
	cmp	%r11,%r4
	xjrne	failed
	ld.w	%r10,%r13

	xld.w	%r11,512
1:	.short	0xaf54
	add	%r4,1
	.short	0x0554
	jrne	1b
	sub	%r11,1
	cmp	%r11,0
	jrne	1b
	# Both words of the pair advance together. ll.d must never return
	# words from different stores, and an increment must never be lost.
	xld.w	%r9,512
	xld.w	%r11,both
1:	.short	0xeebc   /* ll.d %r12,[%r11] */
	cmp	%r12,%r13
	xjrne	failed
	add	%r12,1
	add	%r13,1
	.short	0xefbc   /* sc.d [%r11],%r12 */
	jrne	1b
	sub	%r9,1
	cmp	%r9,0
	jrne	1b
	# Signal CPU0 with one distinct bit per producer.
	xld.w	%r9,masks
	ld.w	%r4,%r8
	sll	%r4,2
	add	%r9,%r4
	ld.w	%r11,[%r9]
	xld.w	%r9,0x00c00120
	ld.w	[%r9],%r11
	# Warm and reserve the same completion word on every CPU before
	# letting CPU0 notify the device. The done flags are on another line.
	xld.w	%r6,returned
	.short	0xaf64   /* ll.w %r4,[%r6] */
	cmp	%r4,0
	xjrne	failed
	ld.w	%r4,1
	ld.w	[%r7],%r4
	cmp	%r8,0
	xjrne	wait_dma

	ld.w	%r11,%r10
1:	ld.w	%r4,[%r7]
	cmp	%r4,1
	jrne	1b
	add	%r7,4
	sub	%r11,1
	cmp	%r11,0
	jrne	1b
	ld.w	%r4,[%r9]
	ld.w	%r11,3
	cmp	%r10,2
	jreq	1f
	ld.w	%r11,15
1:	cmp	%r4,%r11
	jrne	failed
	add	%r9,16
	ld.w	[%r9],%r11
	sub	%r9,16
	ld.w	%r4,[%r9]
	cmp	%r4,0
	jrne	failed
	ld.w	%r4,[%r5]
	ld.w	%r11,%r10
	sll	%r11,9
	cmp	%r4,%r11
	jrne	failed
	xld.w	%r4,both
	ld.w	%r12,[%r4]+
	ld.w	%r13,[%r4]
	cmp	%r12,%r11
	jrne	failed
	cmp	%r13,%r11
	jrne	failed
	jp	start_dma
failed:
	jp	failed

start_dma:
	# Ask virtio-rng for four bytes. Its used-ring write goes through
	# the actual ARM window and must break every CPU's reservation.
	xld.w	%r7,done
	xld.w	%r9,0x00404000
	ld.w	%r4,0
	xld.w	[%r9+0x70],%r4
	ld.w	%r4,1
	xld.w	[%r9+0x70],%r4
	ld.w	%r4,3
	xld.w	[%r9+0x70],%r4
	ld.w	%r4,1
	xld.w	[%r9+0x24],%r4
	xld.w	[%r9+0x20],%r4  /* VIRTIO_F_VERSION_1 */
	ld.w	%r4,11
	xld.w	[%r9+0x70],%r4
	ld.w	%r4,0
	xld.w	[%r9+0x30],%r4
	ld.w	%r4,1
	xld.w	[%r9+0x38],%r4
	xld.w	%r4,descriptor
	xld.w	[%r9+0x80],%r4
	xld.w	%r4,available
	xld.w	[%r9+0x90],%r4
	xld.w	%r4,used
	xld.w	[%r9+0xa0],%r4
	ld.w	%r4,1
	xld.w	[%r9+0x44],%r4
	ld.w	%r4,15
	xld.w	[%r9+0x70],%r4
	ld.w	%r4,0
	xld.w	[%r9+0x50],%r4

wait_dma:
	ld.w	%r4,[%r6]
	cmp	%r4,4
	jrne	wait_dma
	.short	0x0564   /* sc.w [%r6],%r4 */
	xjreq	failed
	ld.w	%r4,2
	ld.w	[%r7],%r4
	cmp	%r8,0
	jrne	park
1:	ld.w	%r4,[%r7]
	cmp	%r4,2
	jrne	1b
	add	%r7,4
	sub	%r10,1
	cmp	%r10,0
	jrne	1b
	xld.w	%r6,0x00410000
	xld.w	%r4,0x5555
	ld.w	[%r6],%r4
park:
	halt
	jp	park

	.balign 16
count:	.long 0,0,0,0
go:	.long 0,0,0,0
both:	.long 0,0,0,0
done:	.long 0,0,0,0
masks:	.long 1,2,4,8
colors:
	.rept 4
	.long 0,0x00ff00,0xff00ff,0xffffff
	.long 0x123456,0xabcdef,0xff0000,0x0000ff
	.endr
descriptor:	.long entropy,0,4,2
available:	.short 0,1,0,0
	.balign 16
used:	.long 0,0
returned:	.long 0,0
entropy:	.long 0
