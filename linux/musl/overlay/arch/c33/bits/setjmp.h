/* %r0-%r3, the caller's stack pointer and the return address.
 * C33ext also preserves all four words of each of %v8-%v11. */
#ifdef __c33mmu__
typedef unsigned long __jmp_buf[22];
#else
typedef unsigned long __jmp_buf[6];
#endif
