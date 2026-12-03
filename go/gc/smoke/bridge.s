/* Call Go's stack ABI0 from the C33 Linux C ABI. */
	.text
	.p2align 1
	.globl gc_step
	.type gc_step,@function
gc_step:
	sub	%sp, 3
	xld.w	[%sp+0], %r6
	xld.w	[%sp+4], %r7
	xcall	go_step
	xld.w	%r4, [%sp+8]
	add	%sp, 3
	ret
	.size gc_step, .-gc_step
	.section .note.GNU-stack,"",@progbits
	.text
	.globl gc_asm
	.type gc_asm,@function
gc_asm:
	sub	%sp, 3
	xld.w	[%sp+0], %r6
	xcall	go_asm
	xld.w	%r4, [%sp+4]
	add	%sp, 3
	ret
	.size gc_asm, .-gc_asm

	.globl gc_write
	.type gc_write,@function
gc_write:
	sub	%sp, 7
	ld.w	%r4, 1
	xld.w	[%sp+0], %r4
	xld.w	[%sp+4], %r6
	xld.w	[%sp+8], %r7
	xcall	go_write
	xld.w	%r4, [%sp+12]
	add	%sp, 7
	ret
	.size gc_write, .-gc_write

	.globl gc_syscall
	.type gc_syscall,@function
gc_syscall:
	sub	%sp, 11
	xld.w	[%sp+40], %r7
	.irp off,0,4,8,12,16,20,24
	xld.w	%r4, [%r6+\off]
	xld.w	[%sp+\off], %r4
	.endr
	xcall	go_syscall
	xld.w	%r7, [%sp+40]
	xld.w	%r4, [%sp+28]
	xld.w	%r5, [%sp+32]
	xld.w	%r6, [%sp+36]
	xld.w	[%r7+0], %r4
	xld.w	[%r7+4], %r5
	xld.w	[%r7+8], %r6
	add	%sp, 11
	ret
	.size gc_syscall, .-gc_syscall

	.globl gc_narrow
	.type gc_narrow,@function
gc_narrow:
	sub	%sp, 4
	xld.w	[%sp+12], %r7
	xld.w	[%sp+0], %r6
	xcall	go_narrow
	xld.w	%r7, [%sp+12]
	xld.uh	%r4, [%sp+4]
	xld.w	%r5, [%sp+8]
	xld.w	[%r7+0], %r5
	add	%sp, 4
	ret
	.size gc_narrow, .-gc_narrow

	.globl gc_cas
	.type gc_cas,@function
gc_cas:
	sub	%sp, 4
	xld.w	[%sp+0], %r6
	xld.w	[%sp+4], %r7
	xld.w	[%sp+8], %r8
	xcall	go_cas
	xld.ub	%r4, [%sp+12]
	add	%sp, 4
	ret
	.size gc_cas, .-gc_cas

	.globl gc_xchg8
	.type gc_xchg8,@function
gc_xchg8:
	sub	%sp, 3
	xld.w	[%sp+0], %r6
	xld.b	[%sp+4], %r7
	xcall	go_xchg8
	xld.ub	%r4, [%sp+8]
	add	%sp, 3
	ret
	.size gc_xchg8, .-gc_xchg8

	.globl gc_xadd64
	.type gc_xadd64,@function
gc_xadd64:
	sub	%sp, 5
	xld.w	[%sp+0], %r6
	xld.w	[%sp+4], %r7
	xld.w	[%sp+8], %r8
	xcall	go_xadd64
	xld.w	%r4, [%sp+12]
	xld.w	%r5, [%sp+16]
	add	%sp, 5
	ret
	.size gc_xadd64, .-gc_xadd64

	.globl gc_global
	.type gc_global,@function
gc_global:
	sub	%sp, 2
	xld.w	[%sp+0], %r6
	xcall	go_global
	xld.w	%r4, [%sp+4]
	add	%sp, 2
	ret
	.size gc_global, .-gc_global

	.globl gc_stack_probe
	.type gc_stack_probe,@function
gc_stack_probe:
	sub	%sp, 3
	xld.w	[%sp+8], %r13
	ld.w	%r13, %r6
	xld.w	[%sp+0], %r7
	xcall	go_stack_probe
	xld.w	%r4, [%sp+4]
	xld.w	%r13, [%sp+8]
	add	%sp, 3
	ret
	.size gc_stack_probe, .-gc_stack_probe

	.globl gc_arithmetic
	.type gc_arithmetic,@function
gc_arithmetic:
	sub	%sp, 4
	xld.w	[%sp+0], %r6
	xld.w	[%sp+4], %r7
	xld.w	[%sp+8], %r8
	xcall	go_arithmetic
	xld.w	%r4, [%sp+12]
	add	%sp, 4
	ret
	.size gc_arithmetic, .-gc_arithmetic

	.globl gc_nanotime
	.type gc_nanotime,@function
gc_nanotime:
	sub	%sp, 2
	xcall	go_nanotime
	xld.w	%r4, [%sp+0]
	xld.w	%r5, [%sp+4]
	add	%sp, 2
	ret
	.size gc_nanotime, .-gc_nanotime

	.globl gc_copyblock
	.type gc_copyblock,@function
gc_copyblock:
	sub	%sp, 17
	xld.w	[%sp+64], %r7
	.irp off,0,4,8,12,16,20,24,28
	xld.w	%r4, [%r6+\off]
	xld.w	[%sp+\off], %r4
	.endr
	xcall	go_copyblock
	xld.w	%r7, [%sp+64]
	.irp off,0,4,8,12,16,20,24,28
	xld.w	%r4, [%sp+32+\off]
	xld.w	[%r7+\off], %r4
	.endr
	add	%sp, 17
	ret
	.size gc_copyblock, .-gc_copyblock

	.globl gc_divide
	.type gc_divide,@function
gc_divide:
	sub	%sp, 5
	xld.w	[%sp+16], %r8
	xld.w	[%sp+0], %r6
	xld.w	[%sp+4], %r7
	xcall	go_divide
	xld.w	%r4, [%sp+8]
	xld.w	%r5, [%sp+12]
	xld.w	%r8, [%sp+16]
	xld.w	[%r8], %r5
	add	%sp, 5
	ret
	.size gc_divide, .-gc_divide

	.globl gc_mmap
	.type gc_mmap,@function
gc_mmap:
	sub	%sp, 9
	xld.w	[%sp+32], %r7
	xld.w	[%sp+4], %r6
	ld.w	%r4, 0
	xld.w	[%sp+0], %r4
	xld.w	[%sp+20], %r4
	ld.w	%r4, 3
	xld.w	[%sp+8], %r4
	xld.w	%r4, 0x22
	xld.w	[%sp+12], %r4
	ld.w	%r4, -1
	xld.w	[%sp+16], %r4
	xcall	go_mmap
	xld.w	%r4, [%sp+24]
	xld.w	%r5, [%sp+28]
	xld.w	%r7, [%sp+32]
	xld.w	[%r7], %r5
	add	%sp, 9
	ret
	.size gc_mmap, .-gc_mmap

	.globl gc_load_pointer
	.type gc_load_pointer,@function
gc_load_pointer:
	sub	%sp, 2
	xld.w	[%sp+0], %r6
	xcall	go_load_pointer
	xld.w	%r4, [%sp+4]
	add	%sp, 2
	ret
	.size gc_load_pointer, .-gc_load_pointer
