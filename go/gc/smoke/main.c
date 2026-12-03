#define _GNU_SOURCE
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <errno.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern uint32_t gc_step(uint32_t value, uint32_t count);
extern uint32_t gc_asm(uint32_t value);
extern int32_t gc_write(const char *data, uint32_t size);
extern void gc_syscall(const uint32_t args[7], uint32_t results[3]);
extern uint32_t gc_narrow(uint32_t packed_args, int32_t *sum);
extern uint32_t gc_cas(uint32_t *ptr, uint32_t old, uint32_t new);
extern uint32_t gc_xchg8(uint8_t *ptr, uint32_t new);
extern uint64_t gc_xadd64(uint64_t *ptr, int64_t delta);
extern uint32_t gc_global(uint32_t delta);
extern uint32_t gc_stack_probe(const uint32_t g[3], uint32_t arg);
extern uint32_t gc_arithmetic(uint32_t a, uint32_t b, uint32_t count);
extern uint64_t gc_nanotime(void);
extern void gc_copyblock(const uint32_t src[8], uint32_t dst[8]);
extern int32_t gc_divide(int32_t a, int32_t b, int32_t *remainder);
extern void *gc_mmap(uint32_t length, uint32_t *error);
extern uint32_t gc_load_pointer(const uint32_t *ptr);

static void nil_fault(int sig, siginfo_t *info, void *context)
{
    const ucontext_t *uc = context;
    uintptr_t pc = uc->uc_mcontext.pc;
    if (sig == SIGSEGV && info->si_code == SEGV_MAPERR &&
        (uintptr_t)info->si_addr == pc && *(uint16_t *)(pc - 2) == 0x0481)
        _exit(95);
    _exit(96);
}

static uint64_t monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        if (strcmp(argv[1], "unaligned") == 0) {
            _Alignas(8) uint32_t words[3] = {0};
            gc_xadd64((uint64_t *)(void *)&words[1], 1);
        } else if (strcmp(argv[1], "nil") == 0) {
            gc_cas(NULL, 0, 1);
        } else if (strcmp(argv[1], "stack") == 0) {
            const uint32_t g[3] = {0, 0, UINT32_MAX};
            gc_stack_probe(g, 43);
        } else if (strcmp(argv[1], "nilfault") == 0) {
            struct sigaction sa = {.sa_sigaction = nil_fault, .sa_flags = SA_SIGINFO};
            if (sigaction(SIGSEGV, &sa, NULL) != 0)
                return 20;
            gc_load_pointer(NULL);
        }
        return 9;
    }
    static const uint32_t expected[] = {0xfffffff0, 0x3ccfedc4, 0xfffffff1, 0x3ccfedc7, 0xfffffffe};
    for (uint32_t count = 0; count < sizeof(expected) / sizeof(expected[0]); ++count) {
        uint32_t result = gc_step(0xfffffff0, count);
        if (result != expected[count]) {
            printf("gc: count %lu got %08lx want %08lx\n", (unsigned long)count,
                   (unsigned long)result, (unsigned long)expected[count]);
            return 1;
        }
    }
    if (gc_asm(42) != 43)
        return 2;
    int32_t sum;
    if (gc_narrow(0xfed40080, &sum) != 0x1d4 || sum != 65108 ||
        gc_narrow(0xfed40007, &sum) != 0x0d4 || sum != 65243)
        return 6;
    uint32_t word = 41;
    if (gc_cas(&word, 42, 99) || word != 41 ||
        !gc_cas(&word, 41, 42) || word != 42)
        return 7;
    uint8_t bytes[] = {0x32, 0xfe, 0x10};
    if (gc_xchg8(&bytes[1], 0x81) != 0xfe ||
        bytes[0] != 0x32 || bytes[1] != 0x81 || bytes[2] != 0x10)
        return 8;
    _Alignas(8) uint64_t wide = 0x80000000ffffffff;
    if (gc_xadd64(&wide, 1) != 0x8000000100000000 || wide != 0x8000000100000000)
        return 10;
    if (gc_global(1) != 0xfedcba99 || gc_global(2) != 0xfedcba9b)
        return 11;
    const uint32_t g[3] = {0};
    if (gc_stack_probe(g, 43) != 43)
        return 12;
    if (gc_arithmetic(0x80000000, 3, 0) != 2 ||
        gc_arithmetic(0x80000000, 3, 1) != 0x80000000 ||
        gc_arithmetic(0x80000000, 3, 31) != 0xffffffff ||
        gc_arithmetic(0x80000000, 3, 32) != 0xfffffffe)
        return 13;
    uint64_t before = monotonic_ns();
    uint64_t now = gc_nanotime();
    uint64_t after = monotonic_ns();
    if (before == 0 || now < before || now > after)
        return 14;
    const uint32_t src[8] = {0, 1, 2, 4, 8, 16, 0x80000000, 0xffffffff};
    uint32_t dst[8] = {0};
    gc_copyblock(src, dst);
    if (memcmp(src, dst, sizeof(src)) != 0)
        return 15;
    int32_t remainder;
    if (gc_divide(-27, 4, &remainder) != -6 || remainder != -3 ||
        gc_divide(INT32_MIN, -1, &remainder) != INT32_MIN || remainder != 0)
        return 16;
    uint32_t map_error;
    volatile uint32_t *page = gc_mmap(4096, &map_error);
    if (page == NULL || map_error != 0)
        return 17;
    page[1023] = 0xabcdef;
    if (page[1023] != 0xabcdef || munmap((void *)page, 4096) != 0)
        return 18;
    if (gc_mmap(0, &map_error) != NULL || map_error != EINVAL)
        return 19;
    if (gc_load_pointer(&src[6]) != 0x80000000)
        return 21;
    uint32_t args[7] = {SYS_getpid};
    uint32_t results[3];
    gc_syscall(args, results);
    if (results[0] != (uint32_t)getpid() || results[1] != 0 || results[2] != 0)
        return 3;
    args[0] = SYS_close;
    args[1] = UINT32_MAX;
    gc_syscall(args, results);
    if (results[0] != UINT32_MAX || results[1] != 0 || results[2] != EBADF)
        return 4;
    static const char passed[] = "gc: Go 1.27 code, syscalls and atomics passed on C33\n";
    if (gc_write(passed, sizeof(passed) - 1) != sizeof(passed) - 1)
        return 5;
    return 0;
}
