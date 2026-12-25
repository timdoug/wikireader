/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_FUTEX_H
#define _ASM_C33_FUTEX_H

#ifndef CONFIG_SMP
#include <asm-generic/futex.h>
#else
#include <linux/futex.h>
#include <linux/uaccess.h>

int futex_atomic_cmpxchg_inatomic(u32 *uval, u32 __user *uaddr,
				 u32 oldval, u32 newval);

static inline int arch_futex_atomic_op_inuser(int op, u32 arg, int *oval,
					     u32 __user *uaddr)
{
	u32 old, new, seen;
	int err;

	if (get_user(old, uaddr))
		return -EFAULT;
	for (;;) {
		switch (op) {
		case FUTEX_OP_SET:  new = arg; break;
		case FUTEX_OP_ADD:  new = old + arg; break;
		case FUTEX_OP_OR:   new = old | arg; break;
		case FUTEX_OP_ANDN: new = old & ~arg; break;
		case FUTEX_OP_XOR:  new = old ^ arg; break;
		default: return -ENOSYS;
		}
		err = futex_atomic_cmpxchg_inatomic(&seen, uaddr, old, new);
		if (err)
			return err;
		if (seen == old) {
			*oval = old;
			return 0;
		}
		old = seen;
	}
}
#endif
#endif
