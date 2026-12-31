/*
 * Lockstep comparison of qemu-c33 against wremu's C33 core.
 *
 *   qemu-c33 -plugin libc33-lockstep.so[,fatal=on][,max=N] PROGRAM ...
 *
 * emulator/src/c33.c, the core of wremu-kv260, is linked in and set to the
 * extended core in user mode with the MMU off. wremu's loads go to the
 * guest's memory through the plugin API and wremu's stores are held in a
 * buffer, so qemu's memory is the only memory. Before each unit qemu
 * executes (up to two ext prefixes, the instruction and a delay slot: one
 * TCG instruction),
 * the state wremu left after the previous unit is compared with qemu's,
 * register by register, and each buffered store with the bytes now in
 * memory; then wremu executes the unit.
 *
 * The comparison pauses where the kernel takes over. wremu does not
 * execute int 0, and wremu's state is set to qemu's after the syscall. The
 * same is done after a signal frame, which linux-user/c33/signal.c
 * reports through the exception callback, and after any exception wremu
 * takes, since the kernel completes those. Only the first vCPU is
 * followed.
 *
 * A difference is reported with the unit before it and wremu's state is
 * replaced by qemu's. fatal=on exits with status 3 at the first one; max
 * limits the reports (20).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

#include "c33.h"

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

/* The registers read from qemu, in the order of the gdb feature. */
enum {
    REG_SP = 16, REG_ALR, REG_AHR, REG_PSR, REG_TP, NREGS
};
static const char *const reg_names[NREGS] = {
    "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7",
    "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
    "sp", "alr", "ahr", "psr", "tp",
};

#define PSR_COMPARED (PSR_N | PSR_Z | PSR_V | PSR_C | PSR_IE | PSR_IL_MASK | \
                      PSR_U)
#define MAX_WRITES 64
#define MAX_UNIT 6          /* halfwords */

struct unit {
    uint64_t pc;
    unsigned n;
    uint16_t hw[MAX_UNIT];
    bool syscall;
};

struct store {
    uint32_t addr, value;
    unsigned size;
};

static struct {
    struct c33 core;
    struct qemu_plugin_register *reg[NREGS];
    struct qemu_plugin_register *vreg[16];
    GByteArray *buf;

    bool adopt;             /* take qemu's state at the next unit */
    bool reserved;          /* the address and value of the last ll.w or ll.d */
    uint32_t reserved_addr, reserved_value, reserved_high;
    bool reserved_pair;     /* the last one was ll.d */
    bool read_failed;       /* a load of wremu's had no memory */
    const struct unit *last;
    struct store stores[MAX_WRITES];
    unsigned n_stores;
    bool stores_overflowed;

    uint64_t units, syscalls, signals, traps, read_failures, racy;
    uint64_t differences, reported;
} ls;

static bool fatal;
static int live_vcpus;      /* threads of the guest */
static uint64_t max_reports = 20;
static bool followed;       /* the first vCPU's registers were found */

/* ---- wremu's bus ------------------------------------------------------- */

static uint32_t bus_read(void *ctx, uint32_t addr, unsigned size)
{
    uint8_t bytes[4] = { 0 };
    uint32_t v = 0;

    if (qemu_plugin_read_memory_vaddr(addr, ls.buf, size)) {
        memcpy(bytes, ls.buf->data, size);
    } else {
        ls.read_failed = true;
    }
    /* Stores of this unit, oldest first, cover what memory still holds. */
    for (unsigned i = 0; i < ls.n_stores; i++) {
        const struct store *s = &ls.stores[i];

        for (unsigned b = 0; b < s->size; b++) {
            uint32_t at = s->addr + b;

            if (at - addr < size) {
                bytes[at - addr] = s->value >> (8 * b);
            }
        }
    }
    for (unsigned i = 0; i < size; i++) {
        v |= (uint32_t)bytes[i] << (8 * i);
    }
    return v;
}

static void bus_write(void *ctx, uint32_t addr, unsigned size, uint32_t value)
{
    if (ls.n_stores == MAX_WRITES) {
        ls.stores_overflowed = true;
        return;
    }
    if (size < 4) {
        value &= (1u << (8 * size)) - 1;
    }
    ls.stores[ls.n_stores++] = (struct store){ addr, value, size };
}

/* ---- qemu's state ------------------------------------------------------ */

static uint32_t read_reg(int i)
{
    uint32_t v = 0;

    g_byte_array_set_size(ls.buf, 0);
    if (qemu_plugin_read_register(ls.reg[i], ls.buf) && ls.buf->len >= 4) {
        memcpy(&v, ls.buf->data, 4);
    }
    return GUINT32_FROM_LE(v);
}

static void read_regs(uint32_t *regs)
{
    for (int i = 0; i < NREGS; i++) {
        regs[i] = read_reg(i);
    }
}

static union c33_vector read_vreg(int i)
{
    union c33_vector v = { { 0 } };

    g_byte_array_set_size(ls.buf, 0);
    if (qemu_plugin_read_register(ls.vreg[i], ls.buf) && ls.buf->len >= 16) {
        memcpy(&v, ls.buf->data, 16);
    }
    return v;
}

static uint32_t core_reg(int i)
{
    switch (i) {
    case REG_SP:
        return ls.core.sr[SR_SP];
    case REG_ALR:
        return ls.core.sr[SR_ALR];
    case REG_AHR:
        return ls.core.sr[SR_AHR];
    case REG_PSR:
        return ls.core.sr[SR_PSR];
    case REG_TP:
        return ls.core.sr[SR_TP];
    default:
        return ls.core.r[i];
    }
}

/* Give wremu qemu's registers, and drop the stores just checked. */
static void sync_regs(const uint32_t *regs, uint64_t pc)
{
    for (int i = 0; i < 16; i++) {
        ls.core.r[i] = regs[i];
    }
    ls.core.sr[SR_SP] = regs[REG_SP];
    ls.core.sr[SR_ALR] = regs[REG_ALR];
    ls.core.sr[SR_AHR] = regs[REG_AHR];
    ls.core.sr[SR_PSR] = regs[REG_PSR];
    ls.core.sr[SR_TP] = regs[REG_TP];
    ls.core.pc = pc;
    ls.n_stores = 0;
    ls.stores_overflowed = false;
}

/* Restart wremu from qemu's state, after the kernel or a difference. */
static void adopt(const uint32_t *regs, uint64_t pc)
{
    sync_regs(regs, pc);
    for (int i = 0; i < 16; i++) {
        ls.core.v[i] = read_vreg(i);
    }
    ls.core.n_ext = 0;
    ls.core.delay_pending = false;
    ls.core.resv_valid = false;
    ls.reserved = false;
    ls.core.halted = false;
    ls.core.fault = NULL;
    ls.core.sleeping = false;
    ls.adopt = false;
}

/* ---- reports ----------------------------------------------------------- */

static void report(GString *s)
{
    ls.differences++;
    if (ls.reported < max_reports) {
        ls.reported++;
        qemu_plugin_outs(s->str);
    }
    if (fatal) {
        qemu_plugin_outs("c33-lockstep: stopping at the first difference\n");
        exit(3);
    }
}

static void describe_last(GString *s)
{
    if (!ls.last) {
        return;
    }
    g_string_append_printf(s, "  after the unit at 0x%08" PRIx64 ":",
                           ls.last->pc);
    for (unsigned i = 0; i < ls.last->n; i++) {
        g_string_append_printf(s, " %04x", ls.last->hw[i]);
    }
    g_string_append(s, "\n");
}

/* Scalar FP writes the same registers as SIMD, even in a delay slot. */
static bool touches_vectors(const struct unit *u)
{
    if (!u || !u->n) {
        return false;
    }
    unsigned op = u->hw[u->n - 1] >> 8;

    return (op >= 0xe0 && op <= 0xed) || (op >= 0xf4 && op <= 0xf7) ||
           (op >= 0xfb && op <= 0xfe) ||
           (op >= 0xf0 && u->n == 2 && (u->hw[0] & 0xe000) == 0xc000);
}

/*
 * Compare wremu's state after the last unit with qemu's at pc; true when
 * they match.
 */
static bool compare(const uint32_t *regs, uint64_t pc, const char *where)
{
    g_autoptr(GString) s = g_string_new(NULL);
    bool differ = false;

    for (int i = 0; i < NREGS; i++) {
        uint32_t mask = i == REG_PSR ? PSR_COMPARED : ~0u;

        if ((core_reg(i) ^ regs[i]) & mask) {
            g_string_append_printf(s, "  %-4s wremu 0x%08x qemu 0x%08x\n",
                                   reg_names[i], core_reg(i) & mask,
                                   regs[i] & mask);
            differ = true;
        }
    }
    for (int i = 0; i < 16 && touches_vectors(ls.last); i++) {
        const union c33_vector v = read_vreg(i), *w = &ls.core.v[i];

        if (memcmp(&v, w, 16)) {
            g_string_append_printf(s, "  v%-3d wremu %08x:%08x:%08x:%08x "
                                   "qemu %08x:%08x:%08x:%08x\n", i, w->w[3],
                                   w->w[2], w->w[1], w->w[0], v.w[3], v.w[2],
                                   v.w[1], v.w[0]);
            differ = true;
        }
    }
    if (ls.core.pc != pc) {
        g_string_append_printf(s, "  pc   wremu 0x%08x qemu 0x%08" PRIx64 "\n",
                               ls.core.pc, pc);
        differ = true;
    }
    for (unsigned i = 0; i < ls.n_stores; i++) {
        const struct store *st = &ls.stores[i];
        uint32_t mem = 0;

        if (!qemu_plugin_read_memory_vaddr(st->addr, ls.buf, st->size)) {
            g_string_append_printf(s, "  store to 0x%08x: unreadable in "
                                   "qemu\n", st->addr);
            differ = true;
            continue;
        }
        for (unsigned b = 0; b < st->size; b++) {
            mem |= (uint32_t)ls.buf->data[b] << (8 * b);
        }
        /* A later store of the same unit may cover an earlier one. */
        bool covered = false;
        for (unsigned j = i + 1; j < ls.n_stores; j++) {
            if (ls.stores[j].addr < st->addr + st->size &&
                st->addr < ls.stores[j].addr + ls.stores[j].size) {
                covered = true;
            }
        }
        if (!covered && mem != st->value) {
            g_string_append_printf(s, "  %u-byte store to 0x%08x: wremu "
                                   "0x%x, qemu memory 0x%x\n", st->size,
                                   st->addr, st->value, mem);
            differ = true;
        }
    }
    if (ls.stores_overflowed) {
        g_string_append(s, "  more stores than the buffer holds\n");
        differ = true;
    }
    if (differ) {
        g_autoptr(GString) head = g_string_new(NULL);

        g_string_append_printf(head, "c33-lockstep: difference %s, unit %"
                               PRIu64 "\n", where, ls.units);
        describe_last(head);
        g_string_append(head, s->str);
        report(head);
    }
    return !differ;
}

/* ---- callbacks --------------------------------------------------------- */

static bool is_ext(uint16_t hw)
{
    return (hw & 0xe000) == 0xc000;
}

/* The unit's instruction, after the prefixes. */
static uint16_t base_insn(const struct unit *u)
{
    unsigned first = 0;

    while (first < u->n && is_ext(u->hw[first])) {
        first++;
    }
    return first < u->n ? u->hw[first] : 0;
}

static bool read_word(uint32_t addr, uint32_t *v)
{
    if (!qemu_plugin_read_memory_vaddr(addr, ls.buf, 4)) {
        return false;
    }
    memcpy(v, ls.buf->data, 4);
    *v = GUINT32_FROM_LE(*v);
    return true;
}

static bool is_ll(uint16_t insn)
{
    return (insn & 0xff00) == 0xaf00 || (insn & 0xff01) == 0xee00;
}

static bool is_sc(uint16_t insn)
{
    return (insn & 0xff00) == 0x0500 || (insn & 0xff01) == 0xef00;
}

/*
 * Another thread's store to the reserved word ends the reservation on
 * hardware, but wremu runs one thread: drop wremu's reservation when the
 * word changed since the ll.w. qemu's sc.w compares the word with the
 * value ll.w read. The same applies to the two words of ll.d and
 * sc.d. A store of the other size is not compared.
 */
static void before_unit(const struct unit *u)
{
    uint16_t insn = base_insn(u);
    uint32_t v;

    if (is_sc(insn) && ls.core.resv_valid && ls.reserved &&
        ls.reserved_pair == ((insn & 0xff00) == 0xef00) &&
        (!read_word(ls.reserved_addr, &v) || v != ls.reserved_value ||
         (ls.reserved_pair && (!read_word(ls.reserved_addr + 4, &v) ||
                               v != ls.reserved_high)))) {
        ls.core.resv_valid = false;
    }
    if (is_ll(insn)) {                          /* ll.w, ll.d %rx,[%ry] */
        ls.reserved = false;
        ls.reserved_addr = ls.core.r[(insn >> 4) & 15];
    }
}

static void after_unit(const struct unit *u)
{
    uint16_t insn = base_insn(u);

    if (is_ll(insn)) {
        ls.reserved = true;
        ls.reserved_value = ls.core.r[insn & 15];
        ls.reserved_pair = (insn & 0xff00) == 0xee00;
        ls.reserved_high = ls.core.r[(insn & 15) | 1];
    }
}

/* Run wremu over one unit: prefixes, the instruction and any slot. */
static void step_unit(void)
{
    for (int i = 0; i < 2 * MAX_UNIT; i++) {
        c33_step(&ls.core);
        if (ls.core.halted || !(ls.core.sr[SR_PSR] & PSR_U) ||
            (!ls.core.n_ext && !ls.core.delay_pending)) {
            return;
        }
    }
}

static void vcpu_insn_exec(unsigned int vcpu_index, void *udata)
{
    const struct unit *u = udata;
    uint32_t regs[NREGS];

    if (vcpu_index != 0 || !followed) {
        return;
    }
    read_regs(regs);
    if (ls.adopt) {
        adopt(regs, u->pc);
    } else if (compare(regs, u->pc, "before the next unit")) {
        sync_regs(regs, u->pc);
    } else {
        adopt(regs, u->pc);
    }
    ls.last = u;
    ls.units++;

    if (u->syscall) {
        /* The kernel's part: take qemu's state after it. */
        ls.syscalls++;
        ls.adopt = true;
        return;
    }
    ls.read_failed = false;
    before_unit(u);
    step_unit();
    after_unit(u);
    if (ls.core.halted) {
        g_autoptr(GString) s = g_string_new(NULL);

        g_string_append_printf(s, "c33-lockstep: wremu stopped at 0x%08x: "
                               "%s\n", ls.core.fault_pc,
                               ls.core.fault ? ls.core.fault : "halted");
        report(s);
        ls.adopt = true;
    } else if (!(ls.core.sr[SR_PSR] & PSR_U)) {
        /* An exception: a signal or the kernel's emulation follows. */
        ls.traps++;
        ls.adopt = true;
    } else if (ls.read_failed) {
        /* A load from unmapped memory; qemu raises SIGSEGV. */
        ls.read_failures++;
        ls.adopt = true;
    } else if (g_atomic_int_get(&live_vcpus) > 1 &&
               (is_ll(base_insn(u)) || is_sc(base_insn(u)))) {
        /*
         * The other threads run on their own host threads, so the word
         * can change between wremu's ll.w or sc.w and qemu's.
         */
        ls.racy++;
        ls.adopt = true;
    }
}

/* A signal frame, from linux-user/c33/signal.c, before it is written. */
static void vcpu_discon(unsigned int vcpu_index,
                        enum qemu_plugin_discon_type type,
                        uint64_t from_pc, uint64_t to_pc, void *userdata)
{
    uint32_t regs[NREGS];

    if (vcpu_index != 0 || !followed) {
        return;
    }
    ls.signals++;
    if (!ls.adopt) {
        /* Interrupted between units: what wremu left must match. */
        read_regs(regs);
        compare(regs, from_pc, "at a signal");
    }
    ls.adopt = true;
}


static void vcpu_tb_trans(struct qemu_plugin_tb *tb, void *userdata)
{
    size_t n = qemu_plugin_tb_n_insns(tb);

    for (size_t i = 0; i < n; i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        struct unit *u = g_new0(struct unit, 1);
        size_t size = qemu_plugin_insn_size(insn);
        u->pc = qemu_plugin_insn_vaddr(insn);
        if (size > sizeof(u->hw)) {
            size = sizeof(u->hw);
        }
        qemu_plugin_insn_data(insn, u->hw, size);
        u->n = size / 2;
        for (unsigned j = 0; j < u->n; j++) {
            u->hw[j] = GUINT16_FROM_LE(u->hw[j]);
        }
        u->syscall = base_insn(u) == 0x0480;                    /* int 0 */
        qemu_plugin_register_vcpu_insn_exec_cb(insn, vcpu_insn_exec,
                                               QEMU_PLUGIN_CB_R_REGS, u);
    }
}

static void vcpu_exit(unsigned int vcpu_index, void *userdata)
{
    g_atomic_int_add(&live_vcpus, -1);
}

static void vcpu_init(unsigned int vcpu_index, void *userdata)
{
    g_autoptr(GArray) regs = NULL;
    unsigned found = 0;

    g_atomic_int_inc(&live_vcpus);
    if (vcpu_index != 0) {
        return;
    }
    regs = qemu_plugin_get_registers();
    for (guint i = 0; i < regs->len; i++) {
        qemu_plugin_reg_descriptor *d =
            &g_array_index(regs, qemu_plugin_reg_descriptor, i);

        for (int r = 0; r < NREGS; r++) {
            if (!strcmp(d->name, reg_names[r])) {
                ls.reg[r] = d->handle;
                found++;
            }
        }
        if (d->name[0] == 'v') {
            unsigned r = g_ascii_strtoull(d->name + 1, NULL, 10);

            if (r < 16) {
                ls.vreg[r] = d->handle;
                found++;
            }
        }
    }
    if (found != NREGS + 16) {
        qemu_plugin_outs("c33-lockstep: the C33 registers were not found\n");
        return;
    }
    followed = true;
    ls.adopt = true;
}

static void plugin_exit(void *userdata)
{
    g_autoptr(GString) s = g_string_new(NULL);

    g_string_printf(s, "c33-lockstep: %" PRIu64 " units, %" PRIu64
                    " syscalls, %" PRIu64 " signals, %" PRIu64
                    " exceptions, %" PRIu64 " unmapped loads, %" PRIu64
                    " ll/sc beside other threads; %" PRIu64
                    " differences\n", ls.units, ls.syscalls, ls.signals,
                    ls.traps, ls.read_failures, ls.racy, ls.differences);
    qemu_plugin_outs(s->str);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,
                                           const qemu_info_t *info,
                                           int argc, char **argv)
{
    for (int i = 0; i < argc; i++) {
        char *opt = argv[i];
        g_auto(GStrv) tokens = g_strsplit(opt, "=", 2);

        if (!strcmp(tokens[0], "fatal")) {
            if (!qemu_plugin_bool_parse(tokens[0], tokens[1], &fatal)) {
                fprintf(stderr, "c33-lockstep: bad option %s\n", opt);
                return -1;
            }
        } else if (!strcmp(tokens[0], "max") && tokens[1]) {
            max_reports = g_ascii_strtoull(tokens[1], NULL, 0);
        } else {
            fprintf(stderr, "c33-lockstep: unknown option %s\n", opt);
            return -1;
        }
    }
    if (strcmp(info->target_name, "c33")) {
        fprintf(stderr, "c33-lockstep: the target is %s, not c33\n",
                info->target_name);
        return -1;
    }

    ls.buf = g_byte_array_new();
    ls.core.bus.read = bus_read;
    ls.core.bus.write = bus_write;
    c33_reset(&ls.core, 0);
    ls.core.extended = true;

    qemu_plugin_register_vcpu_init_cb(id, vcpu_init, NULL);
    qemu_plugin_register_vcpu_exit_cb(id, vcpu_exit, NULL);
    qemu_plugin_register_vcpu_tb_trans_cb(id, vcpu_tb_trans, NULL);
    qemu_plugin_register_vcpu_discon_cb(id, QEMU_PLUGIN_DISCON_EXCEPTION,
                                        vcpu_discon, NULL);
    qemu_plugin_register_atexit_cb(id, plugin_exit, NULL);
    return 0;
}
