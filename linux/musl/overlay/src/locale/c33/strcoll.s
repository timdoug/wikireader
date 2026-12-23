# musl's strcoll and __strcoll_l use strcmp in every locale. Keep the
# comparison in the same module and leave the caller's r15 intact.
	.cfi_sections .debug_frame
	.text
	.global strcoll
	.global __strcoll_l
	.weak strcoll_l
	.hidden __c33_strcmp
	.type strcoll,@function
	.type __strcoll_l,@function
	.type strcoll_l,@function
	.balign 4
strcoll:
__strcoll_l:
strcoll_l:
	.cfi_startproc
	xjp	__c33_strcmp
	.cfi_endproc
	.size strcoll,.-strcoll
	.size __strcoll_l,.-__strcoll_l
	.size strcoll_l,.-strcoll_l
