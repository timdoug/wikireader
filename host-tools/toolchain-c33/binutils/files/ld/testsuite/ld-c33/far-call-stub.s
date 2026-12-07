# A short call and a short jump to a target 4 MiB away, in
# far-call-stub-far.s, reach it through a linker stub, and so does the
# call back.
	.text
	.globl	_start
_start:
	scall	far
	sjp	far
	.space	4 * 1024 * 1024
