/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_UACCESS_H
#define _ASM_C33_UACCESS_H

#ifdef CONFIG_MMU
/*
 * The extended core: user memory is reached through the current page
 * tables, and every instruction that touches it has an exception-table
 * entry. A fault that handle_mm_fault() does not resolve continues at the
 * fixup, which returns -EFAULT or the bytes left (kv260/MMU.md, section
 * 9.2). Supervisor access to user pages is always enabled, so
 * user_access_begin() is access_ok() alone.
 */
#include <linux/align.h>
#include <linux/compiler.h>
#include <linux/errno.h>

unsigned long __c33_copy_user(void *to, const void *from, unsigned long n);
unsigned long __c33_clear_user(void __user *to, unsigned long n);

static __always_inline unsigned long
raw_copy_from_user(void *to, const void __user *from, unsigned long n)
{
	return __c33_copy_user(to, (const void __force *)from, n);
}

static __always_inline unsigned long
raw_copy_to_user(void __user *to, const void *from, unsigned long n)
{
	return __c33_copy_user((void __force *)to, from, n);
}

#define __c33_get_user_asm(insn, x, ptr, err)				\
	__asm__ volatile (						\
		"1:	" insn "	%1,[%2]\n"			\
		"2:\n"							\
		"	.pushsection .text.fixup,\"ax\"\n"		\
		"	.balign	2\n"					\
		"3:	ld.w	%0,%3\n"				\
		"	ld.w	%1,0\n"					\
		"	xjp	2b\n"					\
		"	.popsection\n"					\
		"	.pushsection __ex_table,\"a\"\n"		\
		"	.balign	4\n"					\
		"	.long	1b,3b\n"				\
		"	.popsection\n"					\
		: "+r" (err), "=&r" (x)					\
		: "r" (ptr), "i" (-EFAULT)				\
		: "memory")

#define __c33_put_user_asm(insn, x, ptr, err)				\
	__asm__ volatile (						\
		"1:	" insn "	[%1],%2\n"			\
		"2:\n"							\
		"	.pushsection .text.fixup,\"ax\"\n"		\
		"	.balign	2\n"					\
		"3:	ld.w	%0,%3\n"				\
		"	xjp	2b\n"					\
		"	.popsection\n"					\
		"	.pushsection __ex_table,\"a\"\n"		\
		"	.balign	4\n"					\
		"	.long	1b,3b\n"				\
		"	.popsection\n"					\
		: "+r" (err)						\
		: "r" (ptr), "r" (x), "i" (-EFAULT)			\
		: "memory")

/*
 * A halfword or word in RAM can have any address. An access that faults on
 * the second of two pages changes neither (kv260/MMU.md, section 8.2).
 */
static __always_inline int
__get_user_fn(size_t size, const void __user *from, void *to)
{
	unsigned long v;
	int err = 0;

	if (size == 1) {
		__c33_get_user_asm("ld.ub", v, from, err);
		*(u8 *)to = v;
	} else if (size == 2) {
		__c33_get_user_asm("ld.uh", v, from, err);
		*(u16 *)to = v;
	} else if (size == 4) {
		__c33_get_user_asm("ld.w", v, from, err);
		*(u32 *)to = v;
	} else if (size == 8) {
		__c33_get_user_asm("ld.w", v, from, err);
		((u32 *)to)[0] = v;
		__c33_get_user_asm("ld.w", v, from + 4, err);
		((u32 *)to)[1] = v;
		if (err)
			memset(to, 0, size);
	} else if (raw_copy_from_user(to, from, size)) {
		memset(to, 0, size);
		err = -EFAULT;
	}
	return err;
}
#define __get_user_fn(sz, u, k)	__get_user_fn(sz, u, k)

static __always_inline int
__put_user_fn(size_t size, void __user *to, void *from)
{
	int err = 0;

	if (size == 1)
		__c33_put_user_asm("ld.b", *(u8 *)from, to, err);
	else if (size == 2)
		__c33_put_user_asm("ld.h", *(u16 *)from, to, err);
	else if (size == 4)
		__c33_put_user_asm("ld.w", *(u32 *)from, to, err);
	else if (size == 8) {
		__c33_put_user_asm("ld.w", ((u32 *)from)[0], to, err);
		__c33_put_user_asm("ld.w", ((u32 *)from)[1], to + 4, err);
	} else if (raw_copy_to_user(to, from, size))
		err = -EFAULT;
	return err;
}
#define __put_user_fn(sz, u, k)	__put_user_fn(sz, u, k)

static inline __must_check unsigned long
__clear_user(void __user *to, unsigned long n)
{
	return __c33_clear_user(to, n);
}
#define __clear_user __clear_user

#define __get_kernel_nofault(dst, src, type, err_label)			\
do {									\
	if (__get_user_fn(sizeof(type),					\
			  (__force const void __user *)(src), (dst)))	\
		goto err_label;						\
} while (0)

#define __put_kernel_nofault(dst, src, type, err_label)			\
do {									\
	if (__put_user_fn(sizeof(type), (__force void __user *)(dst),	\
			  (void *)(src)))				\
		goto err_label;						\
} while (0)

#include <asm-generic/uaccess.h>

#else /* !CONFIG_MMU */

/*
 * No MMU: user memory is ordinary memory.  This is asm-generic's
 * UACCESS_MEMCPY with one difference.  The generic version reaches every
 * 2- and 4-byte user word through get_unaligned, which on this core is a
 * load per byte, because an unaligned word access traps.  User pointers are
 * nearly always aligned, so check and load directly.
 */
#include <linux/align.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <asm/page.h>

/* A0 RAM backs the first page, including the exception vectors. Keep
 * NULL and small offsets from NULL out of userspace copies.
 */
static __always_inline bool __access_ok(const void __user *ptr, unsigned long size)
{
	unsigned long addr = (unsigned long)ptr;

	return !size || (addr >= PAGE_SIZE && size - 1 <= ~addr);
}
#define __access_ok __access_ok

static __always_inline unsigned long
raw_copy_from_user(void *to, const void __user *from, unsigned long n)
{
	memcpy(to, (const void __force *)from, n);
	return 0;
}

static __always_inline unsigned long
raw_copy_to_user(void __user *to, const void *from, unsigned long n)
{
	memcpy((void __force *)to, from, n);
	return 0;
}
#define INLINE_COPY_FROM_USER
#define INLINE_COPY_TO_USER

#define __c33_aligned(p, size) IS_ALIGNED((unsigned long)(p), size)

static __always_inline int
__get_user_fn(size_t size, const void __user *from, void *to)
{
	const void *p = (const void __force *)from;

	BUILD_BUG_ON(!__builtin_constant_p(size));

	switch (size) {
	case 1:
		*(u8 *)to = *(const u8 *)p;
		return 0;
	case 2:
		*(u16 *)to = __c33_aligned(p, 2) ? *(const u16 *)p :
			     get_unaligned((const u16 *)p);
		return 0;
	case 4:
		*(u32 *)to = __c33_aligned(p, 4) ? *(const u32 *)p :
			     get_unaligned((const u32 *)p);
		return 0;
	case 8:
		*(u64 *)to = get_unaligned((const u64 *)p);
		return 0;
	default:
		BUILD_BUG();
		return 0;
	}
}
#define __get_user_fn(sz, u, k)	__get_user_fn(sz, u, k)

static __always_inline int
__put_user_fn(size_t size, void __user *to, void *from)
{
	void *p = (void __force *)to;

	BUILD_BUG_ON(!__builtin_constant_p(size));

	switch (size) {
	case 1:
		*(u8 *)p = *(u8 *)from;
		return 0;
	case 2:
		if (__c33_aligned(p, 2))
			*(u16 *)p = *(u16 *)from;
		else
			put_unaligned(*(u16 *)from, (u16 *)p);
		return 0;
	case 4:
		if (__c33_aligned(p, 4))
			*(u32 *)p = *(u32 *)from;
		else
			put_unaligned(*(u32 *)from, (u32 *)p);
		return 0;
	case 8:
		put_unaligned(*(u64 *)from, (u64 *)p);
		return 0;
	default:
		BUILD_BUG();
		return 0;
	}
}
#define __put_user_fn(sz, u, k)	__put_user_fn(sz, u, k)

#define __get_kernel_nofault(dst, src, type, err_label)			\
do {									\
	*((type *)dst) = get_unaligned((type *)(src));			\
	if (0) /* make sure the label looks used to the compiler */	\
		goto err_label;						\
} while (0)

#define __put_kernel_nofault(dst, src, type, err_label)			\
do {									\
	put_unaligned(*((type *)src), (type *)(dst));			\
	if (0) /* make sure the label looks used to the compiler */	\
		goto err_label;						\
} while (0)

#include <asm-generic/uaccess.h>

#endif /* CONFIG_MMU */

#endif
