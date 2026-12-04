/* Differential checks for the functional CPU and ARM64 block compiler. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/c33_jit.h"
#include "../c33_forms.h"
#include "../c33_pe_valid.h"

enum { SIZE = 65536, CODE = 0x1000, DATA = 0x4000, OUT = 0xa000 };
static uint8_t native_ram[SIZE], ref_ram[SIZE];
static uint32_t rng = 0x123a456b;

static uint32_t random_word(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint32_t read_ram(void *ctx, uint32_t addr, unsigned len)
{
    uint32_t offset = addr - SDRAM_BASE, result = 0;
    assert(offset < SIZE && len <= SIZE - offset);
    memcpy(&result, (uint8_t *)ctx + offset, len);
    return result;
}

static void write_ram(void *ctx, uint32_t addr, unsigned len, uint32_t value)
{
    uint32_t offset = addr - SDRAM_BASE;
    assert(offset < SIZE && len <= SIZE - offset);
    memcpy((uint8_t *)ctx + offset, &value, len);
}

static uint16_t encode(unsigned op, unsigned shape, unsigned a, unsigned b)
{
    for (unsigned word = 0; word <= UINT16_MAX; word++) {
        if (!(c33_pe_valid[word >> 3] & (1 << (word & 7))))
            continue;
        const struct c33_form *f = &c33_forms[c33_form_of[word]];
        if (f->op != op || f->shape_id != shape)
            continue;
        unsigned va = (word >> f->f[0].shift) & ((1u << f->f[0].width) - 1);
        unsigned vb = (word >> f->f[1].shift) & ((1u << f->f[1].width) - 1);
        if (a == va && b == vb)
            return word;
    }
    fprintf(stderr, "couldn't encode %s shape=%u a=%u b=%u\n", c33_op_name[op], shape, a, b);
    abort();
}

static void code(struct c33_jit *jit, const uint16_t *words, size_t count)
{
    c33_jit_written(jit, SDRAM_BASE + CODE, (unsigned)count * sizeof *words);
    memcpy(native_ram + CODE, words, count * sizeof *words);
    memcpy(ref_ram + CODE, words, count * sizeof *words);
}

static struct c33 make_cpu(uint8_t *ram)
{
    struct c33 cpu = {.bus = {.read = read_ram, .write = write_ram, .ctx = ram}};
    c33_reset(&cpu, SDRAM_BASE + CODE);
    return cpu;
}

static void compare(const struct c33 *native, struct c33 *ref, unsigned retired)
{
    for (unsigned i = 0; i < retired; i++)
        c33_step(ref);
    assert(!ref->halted && !ref->n_ext && !ref->delay_pending);
    assert(native->pc == ref->pc);
    assert(!memcmp(native->r, ref->r, sizeof native->r));
    assert(!memcmp(native->sr, ref->sr, sizeof native->sr));
    assert(!memcmp(native_ram, ref_ram, SIZE));
}

static struct c33_jit_result run_warm(struct c33_jit *jit, struct c33 *cpu,
                                      unsigned steps, unsigned clocks)
{
    struct c33_jit_result run;
    do {
        run = c33_jit_run(jit, cpu, steps, clocks);
    } while (run.stop == C33_JIT_COLD);
    return run;
}

static void linked_loop(struct c33_jit *jit)
{
    uint16_t guest[] = {
        encode(OP_LD_W, SHAPE_R_LRBP, 1, 2),
        encode(OP_ADD, SHAPE_R_R, 4, 1),
        encode(OP_SUB, SHAPE_R_I, 3, 1),
        encode(OP_JREQ, SHAPE_I, 3, 0),
        encode(OP_LD_W, SHAPE_LRBP_R, 5, 1),
        encode(OP_JP, SHAPE_I, 251, 0),
        1 // undefined instruction, the caller handles it
    };
    code(jit, guest, sizeof guest / sizeof guest[0]);
    for (unsigned i = 0; i < 2048; i += 4)
        write_ram(native_ram, SDRAM_BASE + DATA + i, 4, random_word());
    memcpy(ref_ram + DATA, native_ram + DATA, 2048);
    struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
    native.r[2] = ref.r[2] = SDRAM_BASE + DATA;
    native.r[3] = ref.r[3] = 500;
    native.r[5] = ref.r[5] = SDRAM_BASE + OUT;

    struct c33_jit_result run = run_warm(jit, &native, 3, UINT_MAX);
    assert(!run.retired && native.pc == SDRAM_BASE + CODE);
    run = run_warm(jit, &native, UINT_MAX, 10);
    assert(!run.retired && native.pc == SDRAM_BASE + CODE);
    run = run_warm(jit, &native, UINT_MAX, UINT_MAX);
    assert(run.retired == 4 && native.pc == SDRAM_BASE + CODE + 8);
    compare(&native, &ref, run.retired);

    run = run_warm(jit, &native, UINT_MAX, 128);
    assert(run.retired > 4 && run.clocks <= 128);
    compare(&native, &ref, run.retired);
    run = run_warm(jit, &native, UINT_MAX, UINT_MAX);
    assert(run.retired > 2800 && native.pc == SDRAM_BASE + CODE + 12);
    compare(&native, &ref, run.retired);
    printf("Linked loop ran %u instructions in one ARM64 entry.\n", run.retired);
}

static void linked_calls(struct c33_jit *jit)
{
    uint16_t guest[] = {
        encode(OP_CALL, SHAPE_I, 5, 0),
        encode(OP_ADD, SHAPE_R_I, 14, 7),
        encode(OP_SUB, SHAPE_R_I, 13, 1),
        encode(OP_JRNE, SHAPE_I, 253, 0),
        1,
        encode(OP_ADD, SHAPE_R_I, 12, 3),
        encode(OP_RET, SHAPE_NONE, 0, 0)
    };
    code(jit, guest, sizeof guest / sizeof guest[0]);
    struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
    native.r[13] = ref.r[13] = 200;
    native.sr[SR_SP] = ref.sr[SR_SP] = SDRAM_BASE + OUT;
    unsigned total = 0, largest_run = 0;
    while (native.pc != SDRAM_BASE + CODE + 8) {
        struct c33_jit_result run = run_warm(jit, &native, 2000, UINT_MAX);
        assert(run.retired && total < 1200);
        compare(&native, &ref, run.retired);
        total += run.retired;
        if (run.retired > largest_run)
            largest_run = run.retired;
    }
    assert(total == 1200 && largest_run > 1100 && native.r[12] == 600 && native.r[14] == 1400);
    printf("Linked call/return ran %u of %u instructions in one ARM64 entry.\n", largest_run, total);
}

static void memory_vectors(struct c33_jit *jit)
{
    unsigned cases = 0;
    for (unsigned word = 0; word <= UINT16_MAX; word++) {
        if (!(c33_pe_valid[word >> 3] & (1 << (word & 7))))
            continue;
        const struct c33_form *f = &c33_forms[c33_form_of[word]];
        if (f->op != OP_LD_W && f->op != OP_LD_B && f->op != OP_LD_UB &&
            f->op != OP_LD_H && f->op != OP_LD_UH)
            continue;
        switch (f->shape_id) {
        case SHAPE_R_LRB: case SHAPE_R_LRBP: case SHAPE_LRB_R: case SHAPE_LRBP_R:
        case SHAPE_R_LSPPIB: case SHAPE_LSPPIB_R: case SHAPE_R_LDPPIB: case SHAPE_LDPPIB_R:
            break;
        default:
            continue;
        }
        if (random_word() % 13)
            continue;
        for (unsigned n = 0; n <= 2; n++) {
            uint16_t guest[] = {0xc000, 0xc004, (uint16_t)word, 1};
            if (n && ((f->shape_id == SHAPE_R_LSPPIB || f->shape_id == SHAPE_R_LDPPIB) ||
                      (f->shape_id == SHAPE_LSPPIB_R || f->shape_id == SHAPE_LDPPIB_R))) {
                /* Stack/data-pointer displacement is byte-scaled after EXT. */
                if ((word >> 4) & 3)
                    continue;
                guest[1] = 0xc000;
            }
            code(jit, guest + (2 - n), n + 2);
            struct c33 native = make_cpu(native_ram);
            for (unsigned r = 0; r < 16; r++) {
                unsigned off = DATA + 512 * r;
                native.r[r] = SDRAM_BASE + off;
                for (unsigned i = 0; i < 256; i += 4)
                    write_ram(native_ram, SDRAM_BASE + off + i, 4, random_word());
            }
            memcpy(ref_ram + DATA, native_ram + DATA, 512 * 16);
            native.sr[SR_SP] = SDRAM_BASE + DATA;
            native.sr[SR_DP] = SDRAM_BASE + DATA + 512;
            struct c33 ref = native;
            ref.bus.ctx = ref_ram;
            struct c33_jit_result run = run_warm(jit, &native, 24, 300);
            assert(run.retired == n + 1);
            compare(&native, &ref, run.retired);
            cases++;
        }
    }
    printf("%u signed/unsigned, stack, and postincrement memory comparisons matched.\n", cases);
}

static void cross_page_invalidation(struct c33_jit *jit)
{
    uint32_t start = SDRAM_BASE + CODE + 4094;
    uint16_t add = encode(OP_ADD, SHAPE_R_I, 9, 1);
    uint16_t sub = encode(OP_SUB, SHAPE_R_I, 9, 1);
    c33_jit_written(jit, start, 6);
    write_ram(native_ram, start, 2, add);
    write_ram(native_ram, start + 2, 2, add);
    write_ram(native_ram, start + 4, 2, 1);
    memcpy(ref_ram + CODE + 4094, native_ram + CODE + 4094, 6);

    struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
    native.pc = ref.pc = start;
    struct c33_jit_result run = run_warm(jit, &native, 24, 200);
    assert(run.retired == 2 && native.r[9] == 2);
    compare(&native, &ref, run.retired);

    write_ram(native_ram, start + 2, 2, sub);
    write_ram(ref_ram, start + 2, 2, sub);
    c33_jit_written(jit, start + 2, 2);
    native = make_cpu(native_ram);
    ref = make_cpu(ref_ram);
    native.pc = ref.pc = start;
    run = run_warm(jit, &native, 24, 200);
    assert(run.retired == 2 && native.r[9] == 0);
    compare(&native, &ref, run.retired);
    puts("A write on the second page invalidated a block spanning both pages.");
}

static void functional_memory_deadline(void)
{
    struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
    struct mem mem = {.sdram = native_ram, .sdram_size = SIZE};
    struct c33_functional_memory fast = {&mem, 400, false};
    uint16_t guest = encode(OP_LD_W, SHAPE_R_LRB, 1, 2);
    write_ram(native_ram, SDRAM_BASE + CODE, 2, guest);
    write_ram(ref_ram, SDRAM_BASE + CODE, 2, guest);
    native.r[2] = ref.r[2] = SDRAM_BASE + DATA;
    c33_step_functional(&native, &fast);
    assert(!fast.boundary);
    compare(&native, &ref, 1);

    native = make_cpu(native_ram);
    ref = make_cpu(ref_ram);
    native.r[2] = ref.r[2] = SDRAM_BASE + DATA;
    fast.deadline = 6;
    c33_step_functional(&native, &fast);
    assert(fast.boundary);
    compare(&native, &ref, 1);
    puts("Functional RAM uses the timed bus path when its deadline is too close.");
}

static void guards(struct c33_jit *jit)
{
    uint16_t guest[] = {
        encode(OP_ADD, SHAPE_R_I, 12, 1),
        0xc004, // EXT 4
        encode(OP_LD_W, SHAPE_LRB_R, 0, 8),
        1
    };
    uint32_t addresses[] = {0, 0x00f00000, SDRAM_BASE + DATA + 1,
                            SDRAM_BASE + SIZE, SDRAM_BASE + CODE};
    code(jit, guest, 4);
    for (size_t i = 0; i < sizeof addresses / sizeof addresses[0]; i++) {
        struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
        native.r[0] = ref.r[0] = addresses[i];
        struct c33_jit_result run = run_warm(jit, &native, 24, 200);
        assert(run.retired == 1 && native.pc == SDRAM_BASE + CODE + 2);
        compare(&native, &ref, run.retired);
    }

    struct c33 native = make_cpu(native_ram), ref = make_cpu(ref_ram);
    native.r[0] = ref.r[0] = SDRAM_BASE + DATA;
    native.r[8] = ref.r[8] = 0x1a2b3c4d;
    struct c33_jit_result run = run_warm(jit, &native, 24, 200);
    assert(run.retired == 3 && native.pc == SDRAM_BASE + CODE + 6);
    compare(&native, &ref, run.retired);
    assert(read_ram(native_ram, SDRAM_BASE + DATA + 4, 4) == native.r[8]);

    uint16_t replacement[] = {encode(OP_SUB, SHAPE_R_I, 12, 1), 1};
    code(jit, replacement, 2);
    native = make_cpu(native_ram);
    ref = make_cpu(ref_ram);
    run = run_warm(jit, &native, 24, 200);
    assert(run.retired == 1 && native.r[12] == UINT32_MAX);
    compare(&native, &ref, run.retired);
}

static void vectors(struct c33_jit *jit)
{
    unsigned cases = 0;
    const unsigned arithmetic[] = {
        OP_ADD, OP_SUB, OP_CMP, OP_AND, OP_OR, OP_XOR, OP_NOT,
        OP_SLL, OP_SRL, OP_SRA, OP_RL, OP_RR, OP_LD_W
    };
    const unsigned branches[] = {
        OP_JREQ, OP_JRNE, OP_JRGT, OP_JRGE, OP_JRLT, OP_JRLE,
        OP_JRUGT, OP_JRUGE, OP_JRULT, OP_JRULE
    };
    for (unsigned candidate = 0; candidate <= UINT16_MAX; candidate++) {
        if (!(c33_pe_valid[candidate >> 3] & (1 << (candidate & 7))))
            continue;
        const struct c33_form *f = &c33_forms[c33_form_of[candidate]];
        bool test = false, is_branch = false;
        for (unsigned i = 0; i < sizeof arithmetic / sizeof arithmetic[0]; i++)
            if (f->op == arithmetic[i] && (f->shape_id == SHAPE_R_R || f->shape_id == SHAPE_R_I))
                test = true;
        for (unsigned i = 0; i < sizeof branches / sizeof branches[0]; i++)
            if (f->op == branches[i] && (candidate & 255) == 2)
                test = is_branch = true;
        if (!test || (!is_branch && random_word() % 29))
            continue;

        for (unsigned prefixes = 0; prefixes < (is_branch ? 1u : 3u); prefixes++) {
            uint16_t guest[5];
            for (unsigned i = 0; i < prefixes; i++)
                guest[i] = 0xc000 | (random_word() & 0x1fff);
            guest[prefixes] = (uint16_t)candidate;
            guest[prefixes + 1] = guest[prefixes + 2] = 1;
            code(jit, guest, prefixes + 3);
            for (unsigned variant = 0; variant < (is_branch ? 16u : 3u); variant++) {
                struct c33 native = make_cpu(native_ram);
                for (unsigned r = 0; r < 16; r++)
                    native.r[r] = random_word();
                native.sr[SR_PSR] = (is_branch ? variant : random_word() & 15) | PSR_IE;
                struct c33 ref = native;
                ref.bus.ctx = ref_ram;
                struct c33_jit_result run = run_warm(jit, &native, 24, 200);
                if (run.retired != prefixes + 1 || native.pc >= SDRAM_BASE + SIZE) {
                    fprintf(stderr, "word=%04x prefixes=%u retired=%u pc=%08x\n", candidate, prefixes, run.retired, native.pc);
                    abort();
                }
                for (unsigned i = 0; i < run.retired; i++)
                    c33_step(&ref);
                if (native.pc != ref.pc || memcmp(native.r, ref.r, sizeof native.r) ||
                    memcmp(native.sr, ref.sr, sizeof native.sr)) {
                    fprintf(stderr, "word=%04x prefixes=%u native flags=%x reference flags=%x PC=%x/%x\n",
                            candidate, prefixes, native.sr[0], ref.sr[0], native.pc, ref.pc);
                    abort();
                }
                cases++;
            }
        }
    }
    printf("%u arithmetic, flag, prefix, and branch comparisons matched.\n", cases);
}

int main(void)
{
    functional_memory_deadline();
    struct c33_jit *jit = c33_jit_create(native_ram, SIZE);
    if (!jit) {
#if defined(__APPLE__) && defined(__aarch64__)
        perror("allocate native block cache");
        return 1;
#else
        puts("ARM64 JIT checks skipped on this host.");
        return 0;
#endif
    }
    linked_loop(jit);
    linked_calls(jit);
    memory_vectors(jit);
    cross_page_invalidation(jit);
    guards(jit);
    vectors(jit);
    c33_jit_destroy(jit);
    return 0;
}
