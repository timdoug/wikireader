/* Build a standalone CPU test fixture and trace it with the emulator core. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../emulator/src/c33.h"

enum { RAM_SIZE = 0x2000, ENTRY = 0x400 };
static uint8_t ram[RAM_SIZE];
static uint32_t cursor;
static bool tracing;

static unsigned ram_index(uint32_t address)
{
    if ((address >> 16) == 6)
        address += 0x1800;  /* Put the fixed debug area behind its own alias. */
    return address & (RAM_SIZE - 1);
}

static uint32_t read_ram(void *ctx, uint32_t address, unsigned size)
{
    (void)ctx;
    uint32_t value = 0;
    for (unsigned i = 0; i < size; i++)
        value |= (uint32_t)ram[ram_index(address + i)] << (8 * i);
    return value;
}

static void write_ram(void *ctx, uint32_t address, unsigned size, uint32_t value)
{
    (void)ctx;
    if (tracing) {
        uint32_t mask = size == 4 ? UINT32_MAX : (1u << (size * 8)) - 1;
        printf("W %08" PRIx32 " %x %08" PRIx32 "\n", address, size, value & mask);
    }
    for (unsigned i = 0; i < size; i++)
        ram[ram_index(address + i)] = (uint8_t)(value >> (8 * i));
}

static void emit(uint16_t insn)
{
    write_ram(NULL, cursor, 2, insn);
    cursor += 2;
}

static void move_immediate(unsigned reg, uint32_t value)
{
    emit(0xc000 | (value >> 19));
    emit(0xc000 | ((value >> 6) & 0x1fff));
    emit(0x6c00 | ((value & 63) << 4) | reg);
}

static uint32_t next_random(void)
{
    static uint32_t state = 0x243f6a88;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static void handler(unsigned vector, uint32_t address, const uint16_t *code, size_t length)
{
    write_ram(NULL, 4 * vector, 4, address);
    cursor = address;
    for (size_t i = 0; i < length; i++)
        emit(code[i]);
}

#define HANDLER(vector, address, ...) do {                          \
    const uint16_t code[] = { __VA_ARGS__ };                         \
    handler(vector, address, code, sizeof(code) / sizeof(code[0])); \
} while (0)

static void build_fixture(uint32_t *irq_pc, uint32_t *nmi_pc, uint32_t *wake_pc, uint32_t *pair_pc)
{
    write_ram(NULL, 0, 4, ENTRY | 1);    /* The reset vector is rounded down. */
    write_ram(NULL, 0x60000, 4, 0x14a1);
    HANDLER(2, 0x1400, 0x501f, 0x606f, 0x5c1f, 0x04c0); /* Skip all three ext words. */
    HANDLER(3, 0x1420, 0xa4a9, 0x04c0);                 /* Read IDIR, then reti. */
    HANDLER(6, 0x1440, 0x501f, 0x602f, 0x5c1f, 0x04c0); /* Skip the faulting load. */
    HANDLER(7, 0x1460, 0x601a, 0x04c0);                 /* NMI increments r10. */
    HANDLER(14, 0x1480, 0x6018, 0x04c0);                /* int 2 increments r8. */
    HANDLER(20, 0x14c0, 0xa406, 0x04c0);                /* IRQ copies its PSR to r6. */
    cursor = 0x14a0;
    emit(0x6c10);                     /* Debug handler overwrites r0. */
    emit(0x0440);                     /* retd restores it. */
    cursor = 0x14e0;
    emit(0x6017);
    emit(0x0740);                     /* ret.d */
    emit(0x6017);                     /* return delay slot */

    cursor = ENTRY;
    move_immediate(0, RAM_SIZE | 3);
    emit(0xa001);                     /* ld.w %sp,%r0, clears low SP bits */
    emit(0x8400);                     /* sub %sp,0 must preserve SP */
    emit(0x87ff);                     /* largest unsigned word count */
    emit(0x83ff);
    /* Only bits 0 through 4 respond, even when the low bits of the
       immediate name a flag. Check both directions against the model. */
    for (unsigned bit = 32; bit-- > 0;)
        emit(0xbf40 | bit);
    for (unsigned bit = 32; bit-- > 0;)
        emit(0xbf80 | bit);
    for (unsigned reg = 0; reg < 16; reg++)
        move_immediate(reg, next_random());

    /* Aligned EXT/immediate pairs, including a negative extended immediate,
       and a prefix in a delay slot whose consumer must run before the target. */
    if (cursor & 2)
        emit(0);
    *pair_pc = cursor;                /* NMI must resume at the prefix. */
    emit(0xdfff);
    emit(0x6ff1);
    emit(0xc001);
    emit(0x6041);
    emit(0);
    emit(0x1f03);                     /* jp.d past the extended slot */
    emit(0xc000);                     /* first word of the slot */
    emit(0x6001);
    emit(0);                          /* branch target */
    if (cursor & 2)
        emit(0);
    emit(0x1f04);                     /* both prefixes extend the delay slot */
    emit(0xc001);
    emit(0xc002);
    emit(0x6021);
    emit(0);                          /* target, then two prefixes across a word boundary */
    emit(0xc123);
    emit(0xc457);
    emit(0x2231);                     /* extended add with a register source */

    static const uint16_t alu[] = {
        0x2200, 0x2600, 0x2a00, 0x3200, 0x3600, 0x3a00, 0x3e00,
        0x6000, 0x6400, 0x6800, 0x6c00, 0x7000, 0x7400, 0x7800, 0x7c00,
        0x8800, 0x8900, 0x8c00, 0x8d00, 0x9000, 0x9100, 0x9400, 0x9500,
        0x9800, 0x9900, 0x9c00, 0x9d00, 0x9200, 0x9a00,
        0xa100, 0xa200, 0xa500, 0xa600, 0xa900, 0xaa00, 0xad00, 0xae00,
        0xb800, 0xbc00,
    };
    for (unsigned i = 0; i < 512; i++) {
        uint32_t random = next_random();
        if (i % 3 == 1)
            emit(0xc000 | (random & 0x1fff));
        else if (i % 3 == 2) {
            emit(0xc000 | (random & 0x1fff));
            emit(0xc000 | ((random >> 13) & 0x1fff));
        }
        emit(alu[i % (sizeof(alu) / sizeof(alu[0]))] | (random >> 24));
    }

    move_immediate(12, 0x1900);
    move_immediate(11, 0x1901);
    move_immediate(1, 0x80ff8103);
    emit(0x3cc1);                     /* ld.w [%r12],%r1 */
    emit(0x20c2);                     /* ld.b %r2,[%r12] */
    emit(0x25b3);                     /* ld.ub %r3,[%r11]+ */
    emit(0x29b4);                     /* ld.h %r4,[%r11]+ */
    emit(0x2ccc);                     /* ld.uh %r12,[%r12] */
    move_immediate(12, 0x1900);
    emit(0x31cc);                     /* postincrement wins over load if rd == base */
    emit(0x35c1);                     /* byte store with postincrement */
    emit(0x38b1);                     /* halfword store */
    emit(0xc002);
    emit(0x20b5);                     /* prefix extends base-register offset in bytes */
    emit(0xb0b3);                     /* bset */
    emit(0xacb2);                     /* bclr */
    emit(0xb4b0);                     /* bnot */
    emit(0xa8b3);                     /* btst */
    emit(0x8408);                     /* sub %sp,8 words */
    emit(0x5c11);                     /* word store with scaled SP-relative offset */
    emit(0x5012);
    emit(0xc000);
    emit(0x5c41);                     /* prefixed SP offset in bytes */
    emit(0xc000);
    emit(0x5043);
    emit(0x8008);
    emit(0x0011);                     /* push/pop */
    emit(0x0054);
    emit(0x020f);                     /* pushn/popn cover all 16 registers */
    emit(0x6c01);
    emit(0x024f);
    emit(0x0093);                     /* pushs ahr/pops ahr */
    emit(0xa003);
    emit(0x00d3);
    emit(0x0092);                     /* pushs alr alone */
    emit(0xa002);
    emit(0x00d2);
    emit(0xa425);                     /* read back alr, then ahr */
    emit(0xa436);
    emit(0x009f);                     /* unsupported special stack register is a no-op */

    for (unsigned cond = 0; cond < 20; cond++) {
        emit(0xbf80 | (cond % 4));    /* psrclr */
        emit(0xbf40 | ((cond + 1) % 4));
        emit(((0x08 + cond) << 8) | 2);
        emit(0x6018);
    }

    /* JPR takes rd as its displacement even though bits 7:4 name r12.
       Exercise both write bypass and a load that stalls the jump. */
    move_immediate(6, 5);
    emit(0x02c6);                     /* jpr %r6 */
    emit(0x6018);                     /* skipped */
    write_ram(NULL, 0x1910, 4, 6);
    move_immediate(5, 0x1910);
    emit(0x3056);                     /* ld.w %r6,[%r5] */
    emit(0x03c6);                     /* jpr.d %r6 */
    emit(0x6018);                     /* delay slot */
    emit(0x6018);                     /* skipped */

    /* The last set bit falls just outside the shift result, then
       reappears at the other end for a rotate by the same count. */
    move_immediate(5, 31);
    move_immediate(6, 0x40000000);
    emit(0x8956);                     /* srl %r6,%r5 */
    move_immediate(6, 0x40000000);
    emit(0x9956);                     /* rr %r6,%r5 */

    move_immediate(7, 0x14e1);
    emit(0x0707);                     /* call.d %r7 */
    emit(0x6018);
    emit(0xc007);                     /* high branch prefix ignores its low three bits */
    emit(0xc000);
    emit(0x1e02);
    emit(0x6008);                     /* skipped */
    emit(0x0482);                     /* software trap */
    emit(0xe000);                     /* undefined on PE */
    emit(0xc000);
    emit(0xc000);
    emit(0xc000);                     /* prefix overflow */
    emit(0x30c5);                     /* misaligned word access, r12 is 0x1905 */
    if (cursor & 2)
        emit(0);
    /* Exception frame writes can precede the paired retirement. */
    emit(0xc000);
    emit(0x30c5);                     /* prefixed misaligned load */
    emit(0xc000);
    emit(0x3cc5);                     /* prefixed misaligned store */
    emit(0x0400);                     /* brk */
    emit(0xbf44);                     /* psrset IE */
    emit(0xc200);
    *irq_pc = cursor;                 /* IRQ must wait for the extended instruction. */
    emit(0xc353);
    emit(0x6ec4);
    emit(0xbf81);                     /* clear Z */
    emit(0x1903);                     /* false jreq.d still has a delay slot */
    *nmi_pc = cursor;
    emit(0xa4f5);                     /* ld.w %r5,%pc is valid in the slot */
    emit(0x0080);                     /* halt and wake via NMI */
    *wake_pc = cursor;
    emit(0x6010);
    emit(0x0040);                     /* slp is the test terminator */
}

/* Random programs exercise the pipeline's forwarding, stalls and redirects. */
static uint32_t random_state;

static uint32_t rnd(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static unsigned pick(unsigned count)
{
    return (rnd() >> 8) % count;
}

enum { DATA = 0x1900, DATA_SIZE = 0x200, SUBROUTINES = 0x1000, SUBROUTINE_COUNT = 8,
       RANDOM_END = 0xf80 };

static void random_prefixes(void)
{
    for (unsigned count = pick(4) == 0 ? 1 + pick(2) : 0; count; count--)
        emit(0xc000 | (rnd() & 0x1fff));
}

/* One word that neither transfers control nor depends on a prefix. */
static void slot_instruction(void)
{
    static const uint8_t reg_ops[] = { 0x22, 0x26, 0x2a, 0x32, 0x36, 0x3a, 0x2e, 0xa1, 0xa9, 0xb8 };
    unsigned rd = pick(12);
    switch (pick(4)) {
    case 0:
        emit(0x6000 | (pick(8) << 10) | (pick(64) << 4) | rd);
        break;
    case 1:
        emit((pick(2) ? 0x2400 : 0x3400) | (15 << 4) | rd);     /* byte at [%r15] */
        break;
    case 2:
        emit((pick(2) ? 0x5000 : 0x5c00) | ((4 + pick(12)) << 4) | rd); /* word at [%sp+n] */
        break;
    default:
        emit((reg_ops[pick(sizeof(reg_ops))] << 8) | (pick(16) << 4) | rd);
        break;
    }
}

static void random_simple(void)
{
    static const uint8_t reg_ops[] = {
        0x22, 0x26, 0x2a, 0x32, 0x36, 0x3a, 0x3e, 0x2e, 0xa1, 0xa5, 0xa9, 0xad, 0xb8, 0xbc,
        0x92, 0x9a, 0x89, 0x8d, 0x91, 0x95, 0x99, 0x9d, 0xa2, 0xa6, 0xaa, 0xae,
    };
    static const uint8_t shift_ops[] = {
        0x88, 0x8c, 0x90, 0x94, 0x98, 0x9c, 0x23, 0x27, 0x2b, 0x2f, 0x33, 0x37,
    };
    static const uint8_t loads[] = { 0x20, 0x24, 0x28, 0x2c, 0x30 };
    static const uint8_t stores[] = { 0x34, 0x38, 0x3c };
    unsigned rd = pick(12), choice = pick(100);
    if (choice < 35) {
        random_prefixes();
        emit((reg_ops[pick(sizeof(reg_ops))] << 8) | (pick(16) << 4) | rd);
    } else if (choice < 50) {
        random_prefixes();
        emit(0x6000 | (pick(8) << 10) | (pick(64) << 4) | rd);
    } else if (choice < 58) {
        emit((shift_ops[pick(sizeof(shift_ops))] << 8) | (pick(16) << 4) | rd);
    } else if (choice < 72) {
        unsigned op = loads[pick(sizeof(loads))];
        unsigned align = op >= 0x30 ? 4 : op >= 0x28 ? 2 : 1;
        emit(0xc000 | (pick(DATA_SIZE / align) * align));
        emit((op << 8) | (15 << 4) | rd);
    } else if (choice < 82) {
        unsigned op = stores[pick(sizeof(stores))];
        unsigned align = op == 0x3c ? 4 : op == 0x38 ? 2 : 1;
        emit(0xc000 | (pick(DATA_SIZE / align) * align));
        emit((op << 8) | (15 << 4) | pick(16));
    } else if (choice < 90) {
        static const uint8_t sp_ops[] = { 0x40, 0x44, 0x48, 0x4c, 0x50, 0x54, 0x58, 0x5c };
        /* Offset zero holds a subroutine's return address. */
        emit((sp_ops[pick(sizeof(sp_ops))] << 8) | ((4 + pick(12)) << 4) | rd);
    } else if (choice < 94) {
        static const uint8_t bit_ops[] = { 0xa8, 0xac, 0xb0, 0xb4 };
        emit(0xc000 | pick(DATA_SIZE));
        emit((bit_ops[pick(sizeof(bit_ops))] << 8) | (15 << 4) | pick(8));
    } else if (choice < 97) {
        switch (pick(5)) {
        case 0: emit(0xa002 | (pick(16) << 4)); break;            /* ld.w %alr,%rs */
        case 1: emit(0xa003 | (pick(16) << 4)); break;            /* ld.w %ahr,%rs */
        case 2: emit(0xa400 | ((2 + pick(2)) << 4) | rd); break;  /* ld.w %rd,%alr or %ahr */
        case 3: emit(0xa400 | (pick(2) << 4) | rd); break;        /* ld.w %rd,%psr or %sp */
        default:
            emit(0x0093);                                         /* pushs %ahr */
            emit(0xa002 | (pick(16) << 4));
            emit(0x00d3);                                         /* pops %ahr */
            break;
        }
    } else {
        emit((pick(3) ? 0xbf40 : 0xbf80) | (pick(4) == 0 ? 4 : pick(4)));  /* psrset or psrclr */
    }
}

static void random_block(void)
{
    static const uint8_t post_loads[] = { 0x21, 0x25, 0x29, 0x2d, 0x31 };
    static const uint8_t post_stores[] = { 0x35, 0x39, 0x3d };
    unsigned choice = pick(100);
    if (choice < 14) {
        /* Forward branch over a few instructions, with or without a slot. */
        unsigned delayed = pick(2), opcode = 0x08 + 2 * pick(12);
        if (opcode >= 0x1c)
            opcode = 0x1e;
        uint32_t branch = cursor;
        emit(0);
        if (delayed)
            slot_instruction();
        for (unsigned count = pick(4); count; count--)
            random_simple();
        write_ram(NULL, branch, 2, ((opcode + delayed) << 8) | ((cursor - branch) / 2));
    } else if (choice < 20) {
        unsigned delayed = pick(2);
        emit(0x6c00 | ((2 + pick(4)) << 4) | 13);       /* ld.w %r13,count */
        uint32_t top = cursor;
        for (unsigned count = 1 + pick(3); count; count--)
            random_simple();
        emit(0x6400 | (1 << 4) | 13);                   /* sub %r13,1 */
        if (pick(2))
            emit(0x6c00 | (pick(64) << 4) | pick(12));  /* ld.w leaves the flags alone */
        emit(((0x1a + delayed) << 8) | (((int32_t)(top - cursor) / 2) & 0xff));
        if (delayed)
            slot_instruction();
    } else if (choice < 27) {
        uint32_t target = SUBROUTINES + 0x40 * pick(SUBROUTINE_COUNT);
        unsigned delayed = pick(2);
        if (pick(2)) {
            move_immediate(12, target | pick(2));
            emit((delayed ? 0x0700 : 0x0600) | 12);     /* call %r12 */
        } else {
            int32_t offset = ((int32_t)target - (int32_t)(cursor + 2)) / 2;
            emit(0xc000 | ((offset >> 8) & 0x1fff));
            emit(((0x1c + delayed) << 8) | (offset & 0xff));
        }
        if (delayed)
            slot_instruction();
    } else if (choice < 32) {
        unsigned reg = pick(12);
        emit((pick(2) ? 0x0200 : 0x0010) | reg);        /* pushn or push */
        unsigned popn = ram[ram_index(cursor - 1)] == 0x02;
        for (unsigned count = pick(3); count; count--)
            random_simple();
        emit((popn ? 0x0240 : 0x0050) | (popn || pick(2) ? reg : pick(12)));
    } else if (choice < 40) {
        unsigned store = pick(2);
        unsigned op = store ? post_stores[pick(sizeof(post_stores))] : post_loads[pick(sizeof(post_loads))];
        unsigned size = store ? op - 0x35 : op - 0x21;
        unsigned align = size >= 8 ? 4 : size >= 4 ? 2 : 1;
        if (!store)
            align = op == 0x31 ? 4 : op >= 0x29 ? 2 : 1;
        move_immediate(14, DATA + pick((DATA_SIZE - 32) / align) * align);
        for (unsigned count = 1 + pick(4); count; count--) {
            /* A load into its own base keeps the incremented address. */
            emit((op << 8) | (14 << 4) | (!store && pick(8) == 0 ? 14 : pick(12)));
            if (pick(3) == 0)
                random_simple();
        }
    } else if (choice < 44) {
        /* An indirect jump through a register loaded just before it. */
        unsigned delayed = pick(2), skip = pick(3);
        uint32_t target = cursor + 2 * (7 + delayed + skip);
        move_immediate(12, target);
        emit(0x3cfc);                                   /* ld.w [%r15],%r12 */
        emit(0x6c0c);                                   /* ld.w %r12,0 */
        emit(0x30fc);                                   /* ld.w %r12,[%r15] */
        emit((delayed ? 0x0780 : 0x0680) | 12);         /* jp %r12 */
        if (delayed)
            emit(0x6c00 | (pick(64) << 4) | pick(12));  /* slot: ld.w %rd,imm */
        while (skip--)
            emit(0x6c00 | (pick(64) << 4) | pick(12));  /* jumped over */
    } else {
        random_simple();
    }
}

static uint32_t build_random(uint32_t seed)
{
    random_state = seed * 2654435761u + 1;
    write_ram(NULL, 0, 4, ENTRY);
    HANDLER(2, 0x1400, 0x501f, 0x606f, 0x5c1f, 0x04c0);
    HANDLER(3, 0x1420, 0xa4a9, 0x04c0);
    HANDLER(6, 0x1440, 0x501f, 0x602f, 0x5c1f, 0x04c0);
    HANDLER(7, 0x1460, 0x601a, 0x04c0);
    HANDLER(14, 0x1480, 0x6018, 0x04c0);
    HANDLER(20, 0x14c0, 0xa406, 0x04c0);
    for (unsigned i = 0; i < DATA_SIZE; i++)
        ram[DATA + i] = (uint8_t)rnd();

    for (unsigned i = 0; i < SUBROUTINE_COUNT; i++) {
        cursor = SUBROUTINES + 0x40 * i;
        for (unsigned count = pick(4); count; count--)
            random_simple();
        if (pick(2)) {
            emit(0x0740);                               /* ret.d */
            slot_instruction();
        } else {
            emit(0x0640);
        }
    }

    cursor = ENTRY;
    move_immediate(0, RAM_SIZE);
    emit(0xa001);
    emit(0x8410);                                       /* sub %sp,16 words */
    for (unsigned reg = 0; reg < 14; reg++)
        move_immediate(reg, rnd());
    move_immediate(15, DATA);
    emit(0xbf44);                                       /* psrset IE */
    while (cursor < RANDOM_END)
        random_block();
    uint32_t quiet = cursor;
    emit(0xbf44);
    for (unsigned i = 0; i < 8; i++)
        emit(0x0000);
    emit(0x0040);
    return quiet;
}

static void print_retirement(const struct c33 *cpu)
{
    printf("R %08" PRIx32 " %04x %08" PRIx32 " %08" PRIx32 " %08" PRIx32
           " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %x\n",
           cpu->cur_pc, cpu->last_insn, cpu->pc, cpu->sr[SR_PSR], cpu->sr[SR_SP],
           cpu->sr[SR_ALR], cpu->sr[SR_AHR], cpu->sr[SR_TTBR], cpu->sr[SR_IDIR], cpu->sleeping);
    for (unsigned i = 0; i < 16; i++)
        printf("%08" PRIx32 "%c", cpu->r[i], i == 15 ? '\n' : ' ');
}

static bool load_smoke(const char *path)
{
    FILE *program = fopen(path, "rb");
    if (!program) {
        perror(path);
        return false;
    }
    size_t count = fread(ram + ENTRY, 1, 0x1900 - ENTRY, program);
    bool valid = count != 0 && !ferror(program) && feof(program);
    fclose(program);
    if (!valid)
        fprintf(stderr, "invalid program image: %s\n", path);
    write_ram(NULL, 0, 4, ENTRY);
    return valid;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 4)
        return 1;

    bool compiled = argc == 3, random = argc == 4;
    uint32_t irq_pc = UINT32_MAX, nmi_pc = UINT32_MAX, wake_pc = UINT32_MAX;
    uint32_t quiet_pc = UINT32_MAX, pair_pc = UINT32_MAX;
    if (compiled) {
        if (!load_smoke(argv[2]))
            return 1;
    } else if (random) {
        quiet_pc = build_random((uint32_t)strtoul(argv[3], NULL, 0));
    } else {
        build_fixture(&irq_pc, &nmi_pc, &wake_pc, &pair_pc);
    }
    FILE *image = fopen(argv[1], "wb");
    if (!image) {
        perror(argv[1]);
        return 1;
    }
    if (fwrite(ram, 1, sizeof(ram), image) != sizeof(ram) || fclose(image)) {
        perror(argv[1]);
        return 1;
    }

    struct c33 cpu = { .bus = { .read = read_ram, .write = write_ram } };
    c33_reset(&cpu, read_ram(NULL, 0, 4));
    tracing = true;
    unsigned next_interrupt = 40;
    bool quiet = false;
    for (unsigned i = 0; i < (random ? 60000u : 2000u); i++) {
        bool was_sleeping = cpu.sleeping;
        if (cpu.pc == irq_pc && !cpu.irq_pending) {
            puts("I 14 3");
            c33_raise_irq(&cpu, 20, 3);
            irq_pc = UINT32_MAX;
        }
        if (cpu.pc == nmi_pc || cpu.pc == pair_pc || (was_sleeping && cpu.pc == wake_pc)) {
            puts("N");
            c33_raise_nmi(&cpu);
            if (was_sleeping)
                wake_pc = UINT32_MAX;
            else if (cpu.pc == pair_pc)
                pair_pc = UINT32_MAX;
            else
                nmi_pc = UINT32_MAX;
        }
        /* The test bench reads one event after each retirement. */
        quiet = quiet || cpu.pc == quiet_pc;
        if (random && !quiet && i > 60 && next_interrupt-- == 0) {
            next_interrupt = 3 + pick(60);
            if (pick(6) == 0) {
                if (cpu.sp_initialized && !cpu.nmi_active && !cpu.nmi_pending && !cpu.debug_mode) {
                    puts("N");
                    c33_raise_nmi(&cpu);
                }
            } else if (!cpu.irq_pending) {
                puts("I 14 3");
                c33_raise_irq(&cpu, 20, 3);
            }
        }

        c33_step(&cpu);
        if (cpu.halted) {
            fprintf(stderr, "reference stopped at %08" PRIx32 ": %s\n", cpu.fault_pc, cpu.fault);
            return 1;
        }
        if (!was_sleeping)
            print_retirement(&cpu);
        if (cpu.sleeping && cpu.last_insn == 0x0040) {
            if (compiled && read_ram(NULL, 0x1900, 4) != UINT32_C(0xaaaa2475)) {
                fprintf(stderr, "wrong checksum: %08" PRIx32 "\n", read_ram(NULL, 0x1900, 4));
                return 1;
            }
            printf("E %lu\n", random ? cpu.irqs_taken : compiled ? 0ul : 1ul);
            return 0;
        }
    }

    fputs("reference timed out\n", stderr);
    return 1;
}
