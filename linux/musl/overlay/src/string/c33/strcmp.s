	.cfi_sections .debug_frame
	.text
	.global strcmp
	.global __c33_strcmp
	.hidden __c33_strcmp
	.type strcmp,@function
	.type __c33_strcmp,@function
	.balign 4
strcmp:
__c33_strcmp:
	.cfi_startproc
# The branch tests the first byte, then computes the unsigned byte
# difference in its delay slot. A mismatch or either NUL ends the loop.
1:	ld.ub	%r4,[%r6]+
	ld.ub	%r5,[%r7]+
	cmp	%r4,0
	jreq.d	2f
	sub	%r4,%r5
	jreq	1b
2:	ret
	.cfi_endproc
	.size strcmp,.-strcmp
	.size __c33_strcmp,.-__c33_strcmp
