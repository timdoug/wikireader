/* Assembly macros and system calls for C33 Linux.
   Copyright (C) 2026 Free Software Foundation, Inc.
   This file is part of the GNU C Library.

   The GNU C Library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   The GNU C Library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with the GNU C Library.  If not, see
   <https://www.gnu.org/licenses/>.  */

#ifndef _LINUX_C33_SYSDEP_H
#define _LINUX_C33_SYSDEP_H 1

#include <sysdeps/c33/sysdep.h>
#include <sysdeps/unix/sysdep.h>
#include <sysdeps/unix/sysv/linux/sysdep.h>

/* The kernel has only the 64-bit time system calls, which generic code
   reaches by the older names for some.  */
#define __NR_clock_getres	__NR_clock_getres_time64
#define __NR_futex		__NR_futex_time64
#define __NR_ppoll		__NR_ppoll_time64
#define __NR_pselect6		__NR_pselect6_time64
#define __NR_recvmmsg		__NR_recvmmsg_time64
#define __NR_rt_sigtimedwait	__NR_rt_sigtimedwait_time64
#define __NR_semtimedop		__NR_semtimedop_time64
#define __NR_utimensat		__NR_utimensat_time64

/* For RTLD_PRIVATE_ERRNO.  */
#include <dl-sysdep.h>

#include <tls.h>

#undef SYS_ify
#define SYS_ify(syscall_name)	__NR_##syscall_name

/* A system call is int 0 with the number in %r4 and up to six arguments
   in %r6-%r11. The result comes back in %r4, -4095 to -1 for an error,
   and every other register is preserved. A C function takes its first
   four arguments in %r6-%r9 and the rest on the stack, above the return
   address.  */

#ifdef __ASSEMBLER__

# define DO_CALL_ARGS_0
# define DO_CALL_ARGS_1
# define DO_CALL_ARGS_2
# define DO_CALL_ARGS_3
# define DO_CALL_ARGS_4
# define DO_CALL_ARGS_5	xld.w %r10,[%sp+4] ASM_LINE_SEP
# define DO_CALL_ARGS_6	DO_CALL_ARGS_5 xld.w %r11,[%sp+8] ASM_LINE_SEP

# define DO_CALL(syscall_name, args)			\
  DO_CALL_ARGS_##args					\
  xld.w	%r4,SYS_ify (syscall_name)	ASM_LINE_SEP	\
  int	0

/* A system call stub that sets errno and returns -1 for an error.  */
# undef PSEUDO
# define PSEUDO(name, syscall_name, args)		\
  .text					ASM_LINE_SEP	\
  ENTRY (name)				ASM_LINE_SEP	\
  DO_CALL (syscall_name, args)		ASM_LINE_SEP	\
  xcmp	%r4,-4096			ASM_LINE_SEP	\
  jrugt	L (syscall_error)		ASM_LINE_SEP

# undef PSEUDO_END
# define PSEUDO_END(name)				\
  SYSCALL_ERROR_HANDLER			ASM_LINE_SEP	\
  END (name)

/* A system call stub for a call that never fails: the result is
   returned unexamined.  */
# undef PSEUDO_NOERRNO
# define PSEUDO_NOERRNO(name, syscall_name, args)	\
  .text					ASM_LINE_SEP	\
  ENTRY (name)				ASM_LINE_SEP	\
  DO_CALL (syscall_name, args)

# define ret_NOERRNO	ret

# undef PSEUDO_END_NOERRNO
# define PSEUDO_END_NOERRNO(name)	END (name)

/* A system call stub that returns the error number, or zero, and leaves
   errno alone.  */
# undef PSEUDO_ERRVAL
# define PSEUDO_ERRVAL(name, syscall_name, args)	\
  PSEUDO_NOERRNO (name, syscall_name, args)

# define ret_ERRVAL					\
  ld.w	%r5,0				ASM_LINE_SEP	\
  sub	%r5,%r4				ASM_LINE_SEP	\
  ld.w	%r4,%r5				ASM_LINE_SEP	\
  ret

# undef PSEUDO_END_ERRVAL
# define PSEUDO_END_ERRVAL(name)	END (name)

/* __syscall_error sets errno from the kernel's negative result, in %r6,
   and returns -1 to the stub's caller, whose return address is still on
   the stack.  */
# if IS_IN (libc)
#  define SYSCALL_ERROR_JUMP	xjp	HIDDEN_JUMPTARGET (__syscall_error)
# else
#  define SYSCALL_ERROR_JUMP	xjp	__syscall_error
# endif

# define SYSCALL_ERROR_HANDLER				\
L (syscall_error):				ASM_LINE_SEP	\
  ld.w	%r6,%r4				ASM_LINE_SEP	\
  SYSCALL_ERROR_JUMP

#else /* !__ASSEMBLER__ */

# if IS_IN (libc)
extern long int __syscall_error (long int);
hidden_proto (__syscall_error)
# endif

# undef INTERNAL_SYSCALL
# define INTERNAL_SYSCALL(name, nr, args...)			\
  internal_syscall##nr (SYS_ify (name), args)

# undef INTERNAL_SYSCALL_NCS
# define INTERNAL_SYSCALL_NCS(number, nr, args...)		\
  internal_syscall##nr (number, args)

/* The arguments are evaluated before any register variable is set, so
   that one that calls a function cannot change another's register.  */

# define internal_syscall0(number, dummy...)				\
({									\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  __asm__ volatile ("int 0" : "+r" (__r4) : : "memory");		\
  __r4;									\
})

# define internal_syscall1(number, arg0)				\
({									\
  long int __a0 = (long int) (arg0);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  __asm__ volatile ("int 0" : "+r" (__r4) : "r" (__r6) : "memory");	\
  __r4;									\
})

# define internal_syscall2(number, arg0, arg1)				\
({									\
  long int __a0 = (long int) (arg0);					\
  long int __a1 = (long int) (arg1);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  register long int __r7 __asm__ ("r7") = __a1;				\
  __asm__ volatile ("int 0" : "+r" (__r4)				\
		    : "r" (__r6), "r" (__r7) : "memory");		\
  __r4;									\
})

# define internal_syscall3(number, arg0, arg1, arg2)			\
({									\
  long int __a0 = (long int) (arg0);					\
  long int __a1 = (long int) (arg1);					\
  long int __a2 = (long int) (arg2);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  register long int __r7 __asm__ ("r7") = __a1;				\
  register long int __r8 __asm__ ("r8") = __a2;				\
  __asm__ volatile ("int 0" : "+r" (__r4)				\
		    : "r" (__r6), "r" (__r7), "r" (__r8) : "memory");	\
  __r4;									\
})

# define internal_syscall4(number, arg0, arg1, arg2, arg3)		\
({									\
  long int __a0 = (long int) (arg0);					\
  long int __a1 = (long int) (arg1);					\
  long int __a2 = (long int) (arg2);					\
  long int __a3 = (long int) (arg3);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  register long int __r7 __asm__ ("r7") = __a1;				\
  register long int __r8 __asm__ ("r8") = __a2;				\
  register long int __r9 __asm__ ("r9") = __a3;				\
  __asm__ volatile ("int 0" : "+r" (__r4)				\
		    : "r" (__r6), "r" (__r7), "r" (__r8), "r" (__r9)	\
		    : "memory");					\
  __r4;									\
})

# define internal_syscall5(number, arg0, arg1, arg2, arg3, arg4)	\
({									\
  long int __a0 = (long int) (arg0);					\
  long int __a1 = (long int) (arg1);					\
  long int __a2 = (long int) (arg2);					\
  long int __a3 = (long int) (arg3);					\
  long int __a4 = (long int) (arg4);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  register long int __r7 __asm__ ("r7") = __a1;				\
  register long int __r8 __asm__ ("r8") = __a2;				\
  register long int __r9 __asm__ ("r9") = __a3;				\
  register long int __r10 __asm__ ("r10") = __a4;			\
  __asm__ volatile ("int 0" : "+r" (__r4)				\
		    : "r" (__r6), "r" (__r7), "r" (__r8), "r" (__r9),	\
		      "r" (__r10)					\
		    : "memory");					\
  __r4;									\
})

# define internal_syscall6(number, arg0, arg1, arg2, arg3, arg4, arg5)	\
({									\
  long int __a0 = (long int) (arg0);					\
  long int __a1 = (long int) (arg1);					\
  long int __a2 = (long int) (arg2);					\
  long int __a3 = (long int) (arg3);					\
  long int __a4 = (long int) (arg4);					\
  long int __a5 = (long int) (arg5);					\
  register long int __r4 __asm__ ("r4") = (long int) (number);	\
  register long int __r6 __asm__ ("r6") = __a0;				\
  register long int __r7 __asm__ ("r7") = __a1;				\
  register long int __r8 __asm__ ("r8") = __a2;				\
  register long int __r9 __asm__ ("r9") = __a3;				\
  register long int __r10 __asm__ ("r10") = __a4;			\
  register long int __r11 __asm__ ("r11") = __a5;			\
  __asm__ volatile ("int 0" : "+r" (__r4)				\
		    : "r" (__r6), "r" (__r7), "r" (__r8), "r" (__r9),	\
		      "r" (__r10), "r" (__r11)				\
		    : "memory");					\
  __r4;									\
})

#endif /* __ASSEMBLER__ */

#endif /* linux/c33/sysdep.h */
