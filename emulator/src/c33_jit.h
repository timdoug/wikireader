#ifndef C33_JIT_H
#define C33_JIT_H

#include <stddef.h>

#include "c33.h"

struct c33_jit;
enum c33_jit_stop {
    C33_JIT_RAN,
    C33_JIT_INELIGIBLE,
    C33_JIT_CLOCK_LIMIT,
    C33_JIT_PAGE_LIMIT,
    C33_JIT_COLD,
    C33_JIT_UNSUPPORTED,
    C33_JIT_CACHE_FULL,
    C33_JIT_RAM_GUARD,
    C33_JIT_STOP_COUNT
};

struct c33_jit_result {
    unsigned retired;
    unsigned clocks;
    enum c33_jit_stop stop;
};

#if defined(__APPLE__) && defined(__aarch64__)
struct c33_jit *c33_jit_create(uint8_t *ram, uint32_t size);
void c33_jit_destroy(struct c33_jit *jit);
void c33_jit_reset(struct c33_jit *jit);
void c33_jit_written(struct c33_jit *jit, uint32_t address, unsigned bytes);

/* The caller owns peripheral deadlines and runs the interpreter at exits. */
struct c33_jit_result c33_jit_run(struct c33_jit *jit, struct c33 *cpu,
                                  unsigned instruction_limit, unsigned clock_limit);

#else
static inline struct c33_jit *c33_jit_create(uint8_t *ram, uint32_t size)
{
    (void)ram;
    (void)size;
    return NULL;
}

static inline void c33_jit_destroy(struct c33_jit *jit) { (void)jit; }
static inline void c33_jit_reset(struct c33_jit *jit) { (void)jit; }
static inline void c33_jit_written(struct c33_jit *jit, uint32_t address, unsigned bytes)
{
    (void)jit;
    (void)address;
    (void)bytes;
}

static inline struct c33_jit_result c33_jit_run(struct c33_jit *jit, struct c33 *cpu,
                                                unsigned instruction_limit, unsigned clock_limit)
{
    (void)jit;
    (void)cpu;
    (void)instruction_limit;
    (void)clock_limit;
    return (struct c33_jit_result) {.stop = C33_JIT_INELIGIBLE};
}
#endif

#endif
