/* ARM64 block compiler for functional CPU emulation. All emitted data accesses target canonical
 * SDRAM. The surrounding machine remains responsible for exact MMIO and faults.
 */
#if defined(__APPLE__) && defined(__aarch64__)

#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "c33_jit.h"
#include "../c33_forms.h"
#include "../c33_pe_valid.h"

enum {
    PAGE_SHIFT = 12,
    CACHE_WORDS = 1 << 24,
    PAGE_SLOTS = 1 << (PAGE_SHIFT - 1),
    PAGE_LIMIT = 2048,
    MAX_WORDS = 24,
    MAX_HOST_WORDS = 1024,
    RETIRED = 3,
    CLOCK = 16,
    PSR = 11,
    ADDRESS = 12,
    TMP = 13,
    LINK = 14,
    EXIT_PC = 15,
    CODE_PAGES = 17,
    ZERO = 31,
    EQ = 0, NE = 1, HS = 2, LO = 3,
    HI = 8, LS = 9, GE = 10, LT = 11, GT = 12, LE = 13
};

static const unsigned host_reg[16] = {
    19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 5, 6, 7, 8, 9, 10
};

_Static_assert(offsetof(struct c33, r) == 0, "register layout in enter.S");
_Static_assert(offsetof(struct c33, sr) == 64, "PSR layout in enter.S");
_Static_assert(offsetof(struct c33, pc) == 128, "PC layout in enter.S");

extern uint64_t c33_arm64_enter(struct c33 *, const uint8_t *, uint32_t,
                               unsigned, const uint8_t *, const void *, unsigned,
                               const void *);

struct slot {
    const uint32_t *entry;
    uint32_t pc;
    uint8_t words, clocks, hits;
    bool unsupported;
};

_Static_assert(sizeof(struct slot) == 16 && offsetof(struct slot, pc) == 8,
               "slot layout in the generated indirect branch");

struct c33_jit {
    uint8_t *ram, *code_page;
    uint32_t size;
    uint32_t *cache;
    size_t cache_words;
    unsigned page_count, resident_pages;
    struct slot **pages;
};

struct guard {
    unsigned jump, retired, clocks;
    uint32_t pc;
};

struct emitter {
    uint32_t code[MAX_HOST_WORDS];
    struct guard exits[3 * MAX_WORDS + 2];
    unsigned len, exit_count, retired, clocks;
    uint32_t pc;
};

struct decoded {
    const struct c33_form *form;
    unsigned a, b, reg_index;
};

static unsigned emit(struct emitter *e, uint32_t word)
{
    unsigned at = e->len++;
    if (at >= MAX_HOST_WORDS)
        abort();
    e->code[at] = word;
    return at;
}

/* Integer, logical, and load/store register forms put the three operands
 * in the same bit positions. opcode contains the addressing mode.
 */
static void reg(struct emitter *e, uint32_t opcode, unsigned dest, unsigned lhs, unsigned rhs)
{
    emit(e, opcode | (rhs << 16) | (lhs << 5) | dest);
}

static void mov(struct emitter *e, unsigned dest, unsigned src)
{
    if (dest != src)
        reg(e, 0x2a000000, dest, ZERO, src);
}

static void imm(struct emitter *e, unsigned dest, uint32_t value)
{
    emit(e, 0x52800000 | ((value & 0xffff) << 5) | dest); // movz
    if (value >> 16)
        emit(e, 0x72a00000 | ((value >> 16) << 5) | dest); // movk, lsl 16
}

static void pointer(struct emitter *e, unsigned dest, const void *ptr)
{
    uintptr_t value = (uintptr_t)ptr;
    emit(e, 0xd2800000 | ((value & 0xffff) << 5) | dest);
    for (unsigned part = 1; part < 4; part++) {
        unsigned half = (value >> (part * 16)) & 0xffff;
        if (half)
            emit(e, 0xf2800000 | (part << 21) | (half << 5) | dest);
    }
}

static void addsub_imm(struct emitter *e, uint32_t opcode, unsigned dest,
                      unsigned src, unsigned value)
{
    emit(e, opcode | (value << 10) | (src << 5) | dest);
}

static void debit(struct emitter *e, unsigned retired, unsigned clocks)
{
    if (retired) {
        addsub_imm(e, 0x51000000, RETIRED, RETIRED, retired);
        addsub_imm(e, 0x51000000, CLOCK, CLOCK, clocks);
    }
}

static void patch_branch(struct emitter *e, unsigned at)
{
    e->code[at] |= ((e->len - at) & 0x7ffff) << 5;
}

static void guard(struct emitter *e, uint32_t branch)
{
    if (e->exit_count >= sizeof e->exits / sizeof e->exits[0])
        abort();
    e->exits[e->exit_count++] = (struct guard) {
        emit(e, branch), e->retired, e->clocks, e->pc
    };
}

static struct decoded decode(uint16_t word)
{
    if (!(c33_pe_valid[word >> 3] & (1 << (word & 7))))
        return (struct decoded) {0};
    const struct c33_form *f = &c33_forms[c33_form_of[word]];
    unsigned a = (word >> f->f[0].shift) & ((1u << f->f[0].width) - 1);
    unsigned b = (word >> f->f[1].shift) & ((1u << f->f[1].width) - 1);
    return (struct decoded) {f, a, b, f->sreg == 1 ? word & 15 : (word >> 4) & 15};
}

static uint32_t extend(uint32_t value, unsigned width, uint32_t ext, unsigned n,
                       bool sign)
{
    value |= ext << width;
    width += 13 * n;
    if (sign && width && width < 32 && (value & (1u << (width - 1))))
        value |= ~((1u << width) - 1);
    return value;
}

static void load_sr(struct emitter *e, unsigned dest, unsigned sr)
{
    emit(e, 0xb9400000 | ((16 + sr) << 10) | dest);
}

static void store_sr(struct emitter *e, unsigned src, unsigned sr)
{
    emit(e, 0xb9000000 | ((16 + sr) << 10) | src);
}

static void add_displacement(struct emitter *e, unsigned dest, unsigned src, uint32_t disp)
{
    if (!disp) {
        mov(e, dest, src);
    } else if (disp < 4096) {
        addsub_imm(e, 0x11000000, dest, src, disp);
    } else if (-disp < 4096) {
        addsub_imm(e, 0x51000000, dest, src, -disp);
    } else {
        imm(e, TMP, disp);
        reg(e, 0x0b000000, dest, src, TMP);
    }
}

static void read_nzcv(struct emitter *e, unsigned dest)
{
    emit(e, 0xd53b4200 | dest);
}

static void capture_nz(struct emitter *e, unsigned value, bool keep_v)
{
    reg(e, 0x6a000000, ZERO, value, value); // tst
    emit(e, (keep_v ? 0x12040400 : 0x12030000) | (PSR << 5) | TMP);
    read_nzcv(e, PSR);
    reg(e, 0x2a000000, PSR, PSR, TMP);
}

static void ram_offset(struct emitter *e, unsigned size, bool write)
{
    /* RAM size is page aligned and at most 256 MiB. Flipping bit 28
     * maps just its canonical address range to offsets below size.
     */
    emit(e, 0x52040000 | (ADDRESS << 5) | ADDRESS); // eor w12, w12, #SDRAM_BASE
    reg(e, 0x6b000000, ZERO, ADDRESS, 2);
    guard(e, 0x54000000 | HS);
    if (size != 1) {
        emit(e, (size == 4 ? 0x72000400 : 0x72000000) | (ADDRESS << 5) | ZERO);
        guard(e, 0x54000000 | NE);
    }

    if (write) {
        emit(e, 0x53007c00 | (PAGE_SHIFT << 16) | (ADDRESS << 5) | TMP);
        reg(e, 0x38604800, LINK, 4, TMP); // ldrb code_page[offset >> PAGE_SHIFT]
        guard(e, 0x35000000 | LINK);
    }
}

static bool lower_ram(struct emitter *e, struct decoded d, unsigned size,
                      uint32_t ext, unsigned n)
{
    unsigned shape = d.form->shape_id;
    bool load, post = false;
    unsigned data, base;
    uint32_t disp = 0;
    switch (shape) {
    case SHAPE_R_LRBP: case SHAPE_LRBP_R:
        post = true;
        /* fall through */
    case SHAPE_R_LRB: case SHAPE_LRB_R:
        load = shape == SHAPE_R_LRB || shape == SHAPE_R_LRBP;
        base = host_reg[load ? d.b : d.a];
        if (!post)
            disp = ext;
        break;
    case SHAPE_R_LSPPIB: case SHAPE_LSPPIB_R:
    case SHAPE_R_LDPPIB: case SHAPE_LDPPIB_R:
        load = shape == SHAPE_R_LSPPIB || shape == SHAPE_R_LDPPIB;
        load_sr(e, ADDRESS, shape == SHAPE_R_LSPPIB || shape == SHAPE_LSPPIB_R
                            ? SR_SP : SR_DP);
        base = ADDRESS;
        disp = load ? d.b : d.a;
        disp = n ? extend(disp, d.form->f[load].width, ext, n, false) : disp * size;
        break;
    default:
        return false;
    }
    data = host_reg[load ? d.a : d.b];
    add_displacement(e, ADDRESS, base, disp);

    ram_offset(e, size, !load);

    if (load) {
        uint32_t op = size == 4 ? 0xb8604800
                    : size == 2 ? (d.form->op == OP_LD_H ? 0x78e04800 : 0x78604800)
                    : (d.form->op == OP_LD_B ? 0x38e04800 : 0x38604800);
        /* If the destination and postincrement register alias, only
         * the increment survives. The guarded RAM read has no side effect.
         */
        if (!post || data != base)
            reg(e, op, data, 1, ADDRESS);
    } else {
        reg(e, size == 4 ? 0xb8204800 : size == 2 ? 0x78204800 : 0x38204800,
            data, 1, ADDRESS);
    }
    if (post)
        addsub_imm(e, 0x11000000, base, base, size);

    e->clocks += load ? 7 : 4;
    return true;
}

static bool lower_data(struct emitter *e, struct decoded d, uint32_t ext, unsigned n)
{
    unsigned op = d.form->op, shape = d.form->shape_id, a = d.a, b = d.b;
    if (op == OP_NOP)
        return true;
    if (op == OP_LD_W && d.form->nfields == 1 && d.form->sreg) {
        unsigned sr = d.reg_index;
        if (sr != SR_SP && sr != SR_ALR && sr != SR_AHR)
            return false;
        if (d.form->sreg == 2)
            load_sr(e, host_reg[a], sr);
        else if (sr != SR_SP)
            store_sr(e, host_reg[a], sr);
        else
            return false; // Writing SP also changes NMI eligibility.
        return true;
    }
    if ((op == OP_ADD || op == OP_SUB) && shape == SHAPE_SP_I) {
        load_sr(e, ADDRESS, SR_SP);
        addsub_imm(e, op == OP_ADD ? 0x11000000 : 0x51000000,
                   ADDRESS, ADDRESS, a * 4);
        store_sr(e, ADDRESS, SR_SP);
        return true;
    }
    if (op == OP_ADD && shape == SHAPE_R_DP) {
        load_sr(e, ADDRESS, SR_DP);
        reg(e, 0x0b000000, host_reg[a], host_reg[a], ADDRESS);
        return true;
    }
    if (op == OP_LD_W || op == OP_LD_B || op == OP_LD_UB || op == OP_LD_H || op == OP_LD_UH) {
        if (shape != SHAPE_R_R && shape != SHAPE_R_I)
            return lower_ram(e, d, op == OP_LD_W ? 4 : op == OP_LD_H || op == OP_LD_UH ? 2 : 1, ext, n);
        if (shape == SHAPE_R_R) {
            if (op == OP_LD_W) {
                mov(e, host_reg[a], host_reg[b]);
            } else {
                unsigned high = op == OP_LD_B || op == OP_LD_UB ? 7 : 15;
                uint32_t extend_bits = op == OP_LD_B || op == OP_LD_H ? 0x13000000 : 0x53000000;
                emit(e, extend_bits | (high << 10) | (host_reg[b] << 5) | host_reg[a]);
            }
        } else if (op == OP_LD_W) {
            imm(e, host_reg[a], extend(b, d.form->f[1].width, ext, n, true));
        } else {
            return false;
        }
        return true;
    }
    if (shape != SHAPE_R_R && shape != SHAPE_R_I)
        return false;

    unsigned dest = host_reg[a];
    unsigned lhs = dest, rhs = shape == SHAPE_R_R ? host_reg[b] : ADDRESS;
    uint32_t value = extend(b, d.form->f[1].width, ext, n, op != OP_ADD && op != OP_SUB);
    if (shape == SHAPE_R_R && n && (op == OP_ADD || op == OP_SUB || op == OP_CMP ||
                                   op == OP_AND || op == OP_OR || op == OP_XOR)) {
        lhs = rhs;
        rhs = ADDRESS;
        value = ext;
    }
    switch (op) {
    case OP_ADD: case OP_SUB: case OP_CMP: {
        bool sub = op != OP_ADD;
        unsigned out = op == OP_CMP ? ZERO : dest;
        if (rhs == ADDRESS && value < 4096) {
            addsub_imm(e, sub ? 0x71000000 : 0x31000000, out, lhs, value);
        } else {
            if (rhs == ADDRESS)
                imm(e, rhs, value);
            reg(e, sub ? 0x6b000000 : 0x2b000000, out, lhs, rhs);
        }
        read_nzcv(e, PSR);
        if (sub)
            emit(e, 0x52030000 | (PSR << 5) | PSR); // ARM carry is no borrow.
        return true;
    }
    case OP_AND: case OP_OR: case OP_XOR: case OP_NOT:
        if (rhs == ADDRESS)
            imm(e, rhs, value);
        if (op == OP_NOT)
            reg(e, 0x2a200000, dest, ZERO, rhs);
        else
            reg(e, op == OP_AND ? 0x0a000000 : op == OP_OR ? 0x2a000000 : 0x4a000000,
                dest, lhs, rhs);
        capture_nz(e, dest, false);
        return true;
    case OP_SLL: case OP_SLA: case OP_SRL: case OP_SRA: case OP_RL: case OP_RR:
        if (rhs == ADDRESS)
            imm(e, rhs, b & 31);
        if (op == OP_RL) {
            reg(e, 0x4b000000, ADDRESS, ZERO, rhs);
            rhs = ADDRESS;
        }
        reg(e, op == OP_SLL || op == OP_SLA ? 0x1ac02000 : op == OP_SRL ? 0x1ac02400
                : op == OP_SRA ? 0x1ac02800 : 0x1ac02c00, dest, dest, rhs);
        capture_nz(e, dest, true);
        return true;
    default:
        return false;
    }
}

static struct slot *find_slot(struct c33_jit *jit, uint32_t pc)
{
    if (pc & 1 || pc - SDRAM_BASE >= jit->size)
        return NULL;
    uint32_t offset = pc - SDRAM_BASE;
    unsigned page = offset >> PAGE_SHIFT;
    struct slot *slots = jit->pages[page];
    if (!slots) {
        if (jit->resident_pages == PAGE_LIMIT)
            return NULL;
        slots = calloc(PAGE_SLOTS, sizeof *slots);
        if (!slots)
            return NULL;
        jit->pages[page] = slots;
        jit->resident_pages++;
    }
    struct slot *entry = &slots[(offset >> 1) & (PAGE_SLOTS - 1)];
    entry->pc = pc;
    return entry;
}

static void leave(struct emitter *e, uint32_t pc)
{
    imm(e, EXIT_PC, pc);
    emit(e, 0xd65f03c0); // ret to the common register spill
}

static void chain(struct c33_jit *jit, struct emitter *e, uint32_t pc)
{
    struct slot *s = find_slot(jit, pc);
    if (s && !s->unsupported) {
        pointer(e, LINK, &s->entry);
        emit(e, 0xf9400000 | (LINK << 5) | LINK);
        unsigned missing = emit(e, 0xb4000000 | LINK);
        emit(e, 0xd61f0000 | (LINK << 5));
        patch_branch(e, missing);
    }
    leave(e, pc);
}

static void chain_indirect(struct emitter *e)
{
    /* Lookup through the guest RAM page. Slots stay at stable addresses
     * for direct links until the arena is reset between executions.
     */
    emit(e, 0x52040000 | (EXIT_PC << 5) | ADDRESS);
    reg(e, 0x6b000000, ZERO, ADDRESS, 2);
    unsigned outside_ram = emit(e, 0x54000000 | HS);
    emit(e, 0x53007c00 | (PAGE_SHIFT << 16) | (ADDRESS << 5) | TMP);
    reg(e, 0xf8605800, LINK, CODE_PAGES, TMP); // ldr [x17, w13, uxtw #3]
    unsigned no_page = emit(e, 0xb4000000 | LINK);
    emit(e, 0x53010000 | ((PAGE_SHIFT - 1) << 10) | (ADDRESS << 5) | ADDRESS);
    reg(e, 0x8b205000, LINK, LINK, ADDRESS);
    emit(e, 0xf9400000 | (LINK << 5) | LINK);
    unsigned missing = emit(e, 0xb4000000 | LINK);
    emit(e, 0xd61f0000 | (LINK << 5));
    patch_branch(e, outside_ram);
    patch_branch(e, no_page);
    patch_branch(e, missing);
    emit(e, 0xd65f03c0);
}

static void clear_pc_low_bit(struct emitter *e)
{
    emit(e, 0x121f7800 | (EXIT_PC << 5) | EXIT_PC);
}

static void push_return_pc(struct emitter *e, uint32_t pc)
{
    load_sr(e, ADDRESS, SR_SP);
    addsub_imm(e, 0x51000000, ADDRESS, ADDRESS, 4);
    ram_offset(e, 4, true);
    imm(e, TMP, pc);
    reg(e, 0xb8204800, TMP, 1, ADDRESS);
    emit(e, 0x52040000 | (ADDRESS << 5) | ADDRESS);
    store_sr(e, ADDRESS, SR_SP);
    e->clocks += 5;
}

static void pop_return_pc(struct emitter *e)
{
    load_sr(e, ADDRESS, SR_SP);
    ram_offset(e, 4, false);
    reg(e, 0xb8604800, EXIT_PC, 1, ADDRESS);
    clear_pc_low_bit(e);
    emit(e, 0x52040000 | (ADDRESS << 5) | ADDRESS);
    addsub_imm(e, 0x11000000, ADDRESS, ADDRESS, 4);
    store_sr(e, ADDRESS, SR_SP);
    e->clocks += 10;
}

static int branch_condition(unsigned op)
{
    switch (op) {
    case OP_JP: case OP_CALL: return 14; // static target
    case OP_JPR: case OP_RET: return 15; // dynamic target
    case OP_JREQ: return EQ;
    case OP_JRNE: return NE;
    case OP_JRLT: return LT;
    case OP_JRLE: return LE;
    case OP_JRGT: return GT;
    case OP_JRGE: return GE;
    case OP_JRULT: return HS; // C33 carries borrow.
    case OP_JRUGE: return LO;
    case OP_JRUGT: return HI;
    case OP_JRULE: return LS;
    default: return -1;
    }
}

static void compile(struct c33_jit *jit, struct slot *slot)
{
    uint32_t start = slot->pc;
    struct emitter e = {.pc = start};
    unsigned budget = emit(&e, 0);
    guard(&e, 0x54000000 | LO);
    unsigned deadline = emit(&e, 0);
    guard(&e, 0x54000000 | LO);

    int condition = -1;
    uint32_t fallthrough = start, target = start;
    while (e.retired < MAX_WORDS) {
        uint32_t pc = fallthrough, ext = 0;
        unsigned n = 0;
        struct decoded d;
        for (;;) {
            uint32_t off = pc - SDRAM_BASE;
            if (off >= jit->size || e.retired + n >= MAX_WORDS)
                goto finish;
            uint16_t word;
            memcpy(&word, jit->ram + off, sizeof word);
            d = decode(word);
            if (!d.form)
                goto finish;
            if (d.form->op != OP_EXT)
                break;
            if (n == 2)
                goto finish;
            ext = (ext << 13) | d.a;
            pc += 2;
            n++;
        }

        e.pc = fallthrough;
        int branch = branch_condition(d.form->op);
        if (branch >= 0) {
            unsigned op = d.form->op;
            if (op == OP_CALL)
                push_return_pc(&e, pc + 2);
            if (op == OP_RET) {
                pop_return_pc(&e);
                branch = 15;
            } else if (d.form->shape_id == SHAPE_R) {
                mov(&e, EXIT_PC, host_reg[d.a]);
                clear_pc_low_bit(&e);
                if (op == OP_JPR)
                    add_displacement(&e, EXIT_PC, EXIT_PC, pc);
                branch = 15;
            } else {
                uint32_t offset;
                unsigned width = d.form->f[0].width;
                if (n < 2) {
                    offset = extend(d.a, width, ext, n, true);
                } else {
                    uint32_t upper = (ext >> 16) << 21;
                    offset = upper | ((ext & 0x1fff) << width) | d.a;
                }
                target = pc + (offset << 1);
            }
            condition = branch;
            e.clocks += 2;
        } else if (!lower_data(&e, d, ext, n)) {
            break;
        }

        e.retired += n + 1;
        e.clocks += n + 1;
        fallthrough = pc + 2;
        if (condition >= 0)
            break;
    }

finish:
    if (!e.retired) {
        slot->unsupported = true;
        return;
    }
    e.code[budget] = 0x71000000 | (e.retired << 10) | (RETIRED << 5) | ZERO;
    e.code[deadline] = 0x71000000 | (e.clocks << 10) | (CLOCK << 5) | ZERO;
    debit(&e, e.retired, e.clocks);
    if (condition < 0) {
        chain(jit, &e, fallthrough);
    } else if (condition == 14) {
        chain(jit, &e, target);
    } else if (condition == 15) {
        chain_indirect(&e);
    } else {
        unsigned flags = PSR;
        if (condition == HI || condition == LS) {
            flags = LINK;
            emit(&e, 0x52030000 | (PSR << 5) | flags);
        }
        emit(&e, 0xd51b4200 | flags); // msr nzcv, xFlags
        unsigned taken = emit(&e, 0x54000000 | condition);
        chain(jit, &e, fallthrough);
        patch_branch(&e, taken);
        chain(jit, &e, target);
    }

    for (unsigned i = 0; i < e.exit_count; i++) {
        struct guard g = e.exits[i];
        patch_branch(&e, g.jump);
        debit(&e, g.retired, g.clocks);
        leave(&e, g.pc);
    }

    if (e.len > CACHE_WORDS - jit->cache_words)
        return;
    for (unsigned offset = start - SDRAM_BASE; offset < fallthrough - SDRAM_BASE; ) {
        jit->code_page[offset >> PAGE_SHIFT] = 1;
        offset = ((offset >> PAGE_SHIFT) + 1) << PAGE_SHIFT;
    }
    uint32_t *dst = jit->cache + jit->cache_words;
    size_t bytes = e.len * sizeof *dst;
    pthread_jit_write_protect_np(0);
    memcpy(dst, e.code, bytes);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(dst, bytes);
    slot->words = (uint8_t)e.retired;
    slot->clocks = (uint8_t)e.clocks;
    slot->entry = dst;
    jit->cache_words += e.len;
}

struct c33_jit *c33_jit_create(uint8_t *ram, uint32_t size)
{
    if (!ram || !size || size > SDRAM_BASE || size & ((1u << PAGE_SHIFT) - 1))
        return NULL;
    struct c33_jit *jit = calloc(1, sizeof *jit);
    if (!jit)
        return NULL;
    jit->ram = ram;
    jit->size = size;
    jit->page_count = size >> PAGE_SHIFT;
    jit->pages = calloc(jit->page_count, sizeof *jit->pages);
    jit->code_page = calloc(jit->page_count, 1);
    jit->cache = mmap(NULL, CACHE_WORDS * sizeof *jit->cache, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (!jit->pages || !jit->code_page || jit->cache == MAP_FAILED) {
        c33_jit_destroy(jit);
        return NULL;
    }
    return jit;
}

void c33_jit_destroy(struct c33_jit *jit)
{
    if (jit->cache != MAP_FAILED)
        munmap(jit->cache, CACHE_WORDS * sizeof *jit->cache);
    if (jit->pages) {
        for (unsigned i = 0; i < jit->page_count; i++)
            free(jit->pages[i]);
        free(jit->pages);
    }
    free(jit->code_page);
    free(jit);
}

void c33_jit_reset(struct c33_jit *jit)
{
    for (unsigned i = 0; i < jit->page_count; i++) {
        free(jit->pages[i]);
        jit->pages[i] = NULL;
    }
    memset(jit->code_page, 0, jit->page_count);
    jit->cache_words = 0;
    jit->resident_pages = 0;
}

void c33_jit_written(struct c33_jit *jit, uint32_t address, unsigned bytes)
{
    uint32_t offset = address - SDRAM_BASE;
    if (!bytes || offset >= jit->size)
        return;
    bytes = bytes < jit->size - offset ? bytes : jit->size - offset;
    unsigned first = offset >> PAGE_SHIFT, last = (offset + bytes - 1) >> PAGE_SHIFT;
    for (unsigned page = first; page <= last; page++) {
        if (!jit->code_page[page])
            continue;
        uint32_t base = page << PAGE_SHIFT;
        struct slot *slots = jit->pages[page];
        if (slots)
            memset(slots, 0, PAGE_SLOTS * sizeof *slots);
        if (page && jit->pages[page - 1]) {
            struct slot *previous = jit->pages[page - 1];
            for (unsigned i = PAGE_SLOTS - MAX_WORDS; i < PAGE_SLOTS; i++) {
                if (previous[i].entry && previous[i].pc - SDRAM_BASE + previous[i].words * 2 > base)
                    previous[i].entry = NULL;
            }
        }
        jit->code_page[page] = 0;
    }
}

struct c33_jit_result c33_jit_run(struct c33_jit *jit, struct c33 *cpu,
                                  unsigned instruction_limit, unsigned clock_limit)
{
    if (!jit || cpu->halted || cpu->sleeping || cpu->n_ext || cpu->delay_pending ||
        cpu->debug_mode || cpu->nmi_pending || cpu->irq_pending)
        return (struct c33_jit_result) {.stop = C33_JIT_INELIGIBLE};
    if (!instruction_limit || !clock_limit)
        return (struct c33_jit_result) {.stop = C33_JIT_CLOCK_LIMIT};

    struct slot *s = find_slot(jit, cpu->pc);
    if (!s)
        return (struct c33_jit_result) {.stop = C33_JIT_PAGE_LIMIT};
    if (s->unsupported)
        return (struct c33_jit_result) {.stop = C33_JIT_UNSUPPORTED};
    if (!s->entry) {
        if (s->hits < 2) {
            s->hits++;
            return (struct c33_jit_result) {.stop = C33_JIT_COLD};
        }
        if (jit->cache_words > CACHE_WORDS - MAX_HOST_WORDS)
            return (struct c33_jit_result) {.stop = C33_JIT_CACHE_FULL};
        compile(jit, s);
        if (!s->entry)
            return (struct c33_jit_result) {.stop = C33_JIT_UNSUPPORTED};
    }
    if (instruction_limit < s->words || clock_limit < s->clocks)
        return (struct c33_jit_result) {.stop = C33_JIT_CLOCK_LIMIT};

    struct c33_jit_result result = {0};
    uint64_t left = c33_arm64_enter(cpu, jit->ram, jit->size, instruction_limit,
                                    jit->code_page, s->entry, clock_limit, jit->pages);
    result.retired = instruction_limit - (uint32_t)left;
    result.clocks = clock_limit - (left >> 32);
    result.stop = result.retired ? C33_JIT_RAN : C33_JIT_RAM_GUARD;
    return result;
}

#endif
