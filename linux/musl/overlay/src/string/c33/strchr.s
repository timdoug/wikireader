	.cfi_sections .debug_frame
	.text
	.global strchr
	.hidden __c33_find
	.type strchr,@function
	.balign 4
strchr:
	.cfi_startproc
# Searching for NUL succeeds at the terminator. A nonzero byte
# that wasn't found must instead return a null pointer.
	ld.ub	%r8,%r7
	xjp	__c33_find
	.cfi_endproc
	.size strchr,.-strchr
