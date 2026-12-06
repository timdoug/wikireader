/* The extended core holds the thread pointer in %tp.  Without an MMU the
 * kernel publishes the running thread's pointer in a word of on-chip RAM
 * at a fixed address (the kernel's asm/tls.h).  __builtin_thread_pointer
 * compiles to a read of the one the target uses. */
static inline uintptr_t __get_tp()
{
	return (uintptr_t)__builtin_thread_pointer();
}

/* Variant I: the static TLS blocks follow an 8-byte TCB at the thread
 * pointer, at align_up(8, p_align) for the executable's, as ld lays out
 * local-exec offsets. */
#define TLS_ABOVE_TP
#define GAP_ABOVE_TP 8

#define MC_PC pc

#ifdef __FDPIC__
/* Without an MMU nothing protects a guard page: it would only be memory
 * taken from every thread. */
#define DEFAULT_GUARD_SIZE 0

/* A thread's stack is taken whole from 32 MB of RAM. */
#define DEFAULT_STACK_SIZE 65536
#endif
