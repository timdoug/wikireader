/* PC-relative load for static programs and the shared loader. Before
 * the loader has initialized __hwcap, its zero value selects the
 * baseline implementation. Clobbers r12, r14 and the condition codes. */
#ifdef __c33mmu__
#include <bits/hwcap.h>
	.hidden __hwcap
	.macro	test_hwcap mask
	.balign 4
	jp.d	1f
	ld.w	%r12,%pc
	.long	__hwcap-.
1:	ld.w	%r14,[%r12]
	add	%r12,%r14
	ld.w	%r12,[%r12]
	and	%r12,\mask
	.endm
#endif
