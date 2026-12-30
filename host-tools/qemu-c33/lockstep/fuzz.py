#!/usr/bin/env python3
"""Random C33 instructions for comparing qemu-c33 with wremu's core.

    fuzz.py [--seed N] [--count N] FORMS_H PE_VALID_H > fuzz.S

Writes the assembly of fuzz(buffer), a function of COUNT random user-mode
instructions of the extended core, picked as encodings from wremu's own
tables (emulator/c33_forms.h and c33_pe_valid.h), so that every encoding
of an operation is a candidate, ext prefixes included. fuzz-main.c calls
it; run under the lockstep plugin, each unit is compared.

The instructions keep the function runnable: they write r0-r12 only;
memory operands are [%r13], the 16 KiB buffer, and [%sp+imm] in a 1 KiB
frame; post-increments are followed by ld.w %r13,%r14 to put the base
back; pushes are followed by their pops; branches skip one instruction
forward; PSR is written with flags changed only. r15 (__dp) is not
written.
"""
import argparse
import random
import re
import sys

WRITABLE = range(13)
BASE, BASE_COPY = 13, 14
BUFFER = 16384
EXT_OFFSET = 8192           # one ext: an unsigned 13-bit byte offset
FRAME_WORDS = 256

ALU_RR = {"ADD", "SUB", "CMP", "AND", "OR", "XOR", "NOT", "ADC", "SBC",
          "SRL", "SLL", "SRA", "SLA", "RL", "RR", "MLT_H", "MLTU_H",
          "MLT_W", "MLTU_W", "SWAP", "SWAPH", "LD_B", "LD_UB", "LD_H",
          "LD_UH", "LD_W"}
NO_DEST = {"CMP", "MLT_H", "MLTU_H", "MLT_W", "MLTU_W"}
EXT_CONSUMERS = {"ADD", "SUB", "CMP", "AND", "OR", "XOR"}
ALU_RI = {"ADD", "SUB", "CMP", "AND", "OR", "XOR", "NOT", "LD_W", "SRL",
          "SLL", "SRA", "SLA", "RL", "RR"}
SIZE = {"LD_B": 1, "LD_UB": 1, "LD_H": 2, "LD_UH": 2, "LD_W": 4}
JR = ["JREQ", "JRNE", "JRGT", "JRGE", "JRLT", "JRLE", "JRUGT", "JRUGE",
      "JRULT", "JRULE"]
READABLE_SREGS = [0, 1, 2, 3, 9, 10, 11]
WRITABLE_SREGS = [2, 3, 10, 11, 15]


def load_tables(forms_h, valid_h):
    text = open(forms_h).read()
    forms = []
    body = text[text.index("c33_forms[") :]
    for m in re.finditer(r'\{ OP_(\w+), (\d+), \{(.*?)\}\}, SHAPE_(\w+), '
                         r'(\d),', body):
        fields = [tuple(int(x) for x in f.split(","))
                  for f in re.findall(r"\{(\d+,\d+,\d+)\}", "{" + m[3] + "}")]
        forms.append((m[1], fields[: int(m[2])], m[4], int(m[5])))
    of = text[text.index("c33_form_of[65536]") :]
    of = of[of.index("{") + 1 : of.index("};")]
    form_of = [int(x) for x in of.replace("\n", " ").split(",") if x.strip()]
    valid = open(valid_h).read()
    valid = valid[valid.index("{") + 1 : valid.index("};")]
    valid = [int(x, 16) for x in valid.replace("\n", " ").split(",")
             if x.strip()]
    assert len(form_of) == 65536 and len(valid) == 8192
    return forms, form_of, valid


def field(insn, f):
    shift, width, signed = f
    v = (insn >> shift) & ((1 << width) - 1)
    if signed and v >> (width - 1):
        v -= 1 << width
    return v


class Encodings:
    def __init__(self, forms, form_of, valid):
        self.by_shape = {}
        for insn in range(65536):
            if not valid[insn >> 3] & (1 << (insn & 7)):
                continue
            op, fields, shape, sreg = forms[form_of[insn]]
            values = tuple(field(insn, f) for f in fields)
            self.by_shape.setdefault((op, shape), []).append((insn, values))

    def find(self, op, shape, pred=lambda v: True):
        return [i for i, v in self.by_shape.get((op, shape), []) if pred(v)]

    def one(self, op, shape, values):
        found = self.find(op, shape, lambda v: v == tuple(values))
        assert found, (op, shape, values)
        return found[0]


class Generator:
    def __init__(self, enc, rng):
        self.enc = enc
        self.rng = rng
        self.out = []

    def emit(self, *halfwords, comment=""):
        self.out.append((list(halfwords), comment))

    def ext(self, value):
        return self.enc.one("EXT", "I", [value & 0x1FFF])

    def pick(self, op, shape, pred):
        return self.rng.choice(self.enc.find(op, shape, pred))

    def mov(self, rd, rs):
        return self.enc.one("LD_W", "R_R", [rd, rs])

    def load_imm(self, rd, value):
        """ext; ext; ld.w %rd,imm6: the full 32 bits."""
        self.emit(self.ext(value >> 19), self.ext(value >> 6),
                  self.enc.one("LD_W", "R_I", [rd, value & 63]),
                  comment=f"%r{rd} = {value:#x}")

    def prefixes(self, chance):
        n = self.rng.choice([1, 1, 2]) if self.rng.random() < chance else 0
        return [self.ext(self.rng.getrandbits(13)) for _ in range(n)]

    # ---- the kinds of instruction ----

    def alu_rr(self):
        op = self.rng.choice(sorted(ALU_RR))
        dest = op not in NO_DEST
        insn = self.pick(op, "R_R", lambda v: not dest or v[0] in WRITABLE)
        self.emit(*self.prefixes(0.5 if op in EXT_CONSUMERS else 0.1), insn)

    def alu_ri(self):
        op = self.rng.choice(sorted(ALU_RI))
        insn = self.pick(op, "R_I", lambda v: op == "CMP" or
                         v[0] in WRITABLE)
        self.emit(*self.prefixes(0.5), insn)

    def offset_prefix(self, size, limit):
        """One ext with a byte offset, aligned half of the time, or none."""
        if self.rng.random() < 0.5:
            return []
        step = self.rng.choice((size, 1))
        return [self.ext(self.rng.randrange(0, limit - size + 1, step))]

    def memory_base(self):
        op = self.rng.choice(sorted(SIZE))
        size = SIZE[op]
        load = self.rng.random() < 0.5 or op in ("LD_UB", "LD_UH")
        post = self.rng.random() < 0.3
        if load:
            shape = "R_LRBP" if post else "R_LRB"
            insn = self.pick(op, shape, lambda v: v[0] in WRITABLE and
                             v[1] == BASE)
        else:
            shape = "LRBP_R" if post else "LRB_R"
            insn = self.pick(op, shape, lambda v: v[0] == BASE)
        prefix = [] if post else self.offset_prefix(size, EXT_OFFSET)
        if post and self.rng.random() < 0.5:
            self.emit(self.enc.one("ADD", "R_I",
                                   [BASE, self.rng.randrange(32)]))
        self.emit(*prefix, insn)
        if post:
            self.emit(self.mov(BASE, BASE_COPY), comment="base back")

    def memory_sp(self):
        op = self.rng.choice(sorted(SIZE))
        size = SIZE[op]
        load = self.rng.random() < 0.5 or op in ("LD_UB", "LD_UH")
        if self.rng.random() < 0.5:
            # Without ext, the field counts units of the access size.
            prefix, imm = [], None
        else:
            # With one, ext:imm6 is the byte offset.
            offset = self.rng.randrange(0, FRAME_WORDS * 4 - 4,
                                        self.rng.choice((size, 1)))
            prefix, imm = [self.ext(offset >> 6)], offset & 63
        if load:
            insn = self.pick(op, "R_LSPPIB", lambda v: v[0] in WRITABLE and
                             imm in (None, v[1]))
        else:
            insn = self.pick(op, "LSPPIB_R", lambda v: imm in (None, v[0]))
        self.emit(*prefix, insn)

    def bit(self):
        op = self.rng.choice(["BSET", "BCLR", "BNOT", "BTST"])
        insn = self.pick(op, "LRB_I", lambda v: v[0] == BASE)
        self.emit(*self.offset_prefix(1, EXT_OFFSET), insn)

    def sreg(self):
        if self.rng.random() < 0.6:
            reg = self.rng.choice(READABLE_SREGS)
            rd = self.rng.choice(WRITABLE)
            self.emit(0xA400 | (reg << 4) | rd, comment=f"ld.w %r{rd},sreg{reg}")
        else:
            reg = self.rng.choice(WRITABLE_SREGS)
            rs = self.rng.randrange(16)
            self.emit(0xA000 | (rs << 4) | reg, comment=f"ld.w sreg{reg},%r{rs}")

    def psr(self):
        r = self.rng.random()
        if r < 0.4:
            op = self.rng.choice(["PSRSET", "PSRCLR"])
            insn = self.pick(op, "I", lambda v: v[0] != 4)     # IE
            self.emit(insn)
        else:
            # Read PSR, change flags, write it back.
            self.emit(0xA400 | (0 << 4) | 12,
                      self.enc.one("XOR", "R_I", [12, self.rng.randrange(16)]),
                      0xA000 | (12 << 4) | 0, comment="psr flags")

    def stack(self):
        r = self.rng.random()
        if r < 0.4:
            n = self.rng.choice(WRITABLE)
            self.emit(self.enc.one("PUSHN", "R", [n]),
                      self.enc.one("POPN", "R", [n]))
        elif r < 0.7:
            self.emit(self.enc.one("PUSH", "R", [self.rng.randrange(16)]),
                      self.enc.one("POP", "R", [self.rng.choice(WRITABLE)]))
        else:
            reg = self.rng.choice(["ALR", "AHR"])
            self.emit(self.enc.one("PUSHS", reg, []),
                      self.enc.one("POPS", reg, []))

    def simple(self):
        """One halfword without prefixes, for a delay slot."""
        while True:
            op = self.rng.choice(sorted(ALU_RR))
            dest = op not in NO_DEST
            found = self.enc.find(op, "R_R",
                                  lambda v: not dest or v[0] in WRITABLE)
            if found:
                return self.rng.choice(found)

    def branch(self):
        r = self.rng.random()
        cond = self.rng.choice(JR + ["JP"])
        if r < 0.5:
            # Taken, it skips the next instruction.
            self.emit(self.enc.one(cond, "I", [2]), self.simple())
        else:
            # Delayed: the slot, then one instruction skipped when taken.
            slot = self.simple()
            if self.rng.random() < 0.2:
                slot = 0xA4F0 | self.rng.choice(WRITABLE)   # ld.w %rd,%pc
            self.emit(self.enc.one(cond + "_D", "I", [3]), slot,
                      self.simple())

    def align(self):
        opcode = self.rng.choice([0x0400, 0x0600, 0x0700])
        rs = self.rng.randrange(1, 16, 2)
        rd = self.rng.choice(WRITABLE)
        self.emit(opcode | (rs << 4) | rd, comment="align")

    def fill(self):
        base = self.rng.choice((6, 7))
        self.emit(self.mov(base, BASE))
        for _ in range(self.rng.randint(1, 4)):
            src = self.rng.randrange(16)
            self.emit(0xbf00 | (base << 4) | src, comment="fill.w")

    def copy_line(self):
        base = self.rng.choice((10, 11))
        unaligned = self.rng.choice((False, True))
        delta = self.rng.choice([r for r in WRITABLE if r != base])
        src = self.rng.randrange(0, BUFFER - 63, 1 if unaligned else 16)
        dst = self.rng.choice((src & ~15, min((src + 15) & ~15, BUFFER - 64),
                               0, self.rng.randrange(0, BUFFER - 63, 16)))
        self.load_imm(base, src)
        self.emit(self.enc.one("ADD", "R_R", [base, BASE]))
        self.load_imm(delta, (dst - src) & 0xffffffff)
        for _ in range(self.rng.randint(1, 4)):
            self.emit((0x0300 if unaligned else 0xbf00) | (base << 4) | delta,
                      comment="copyu.w" if unaligned else "copy.w")

    def copy565(self):
        base = self.rng.choice((10, 11))
        delta = self.rng.choice([r for r in WRITABLE if r != base])
        src = self.rng.randrange(0, BUFFER - 127, 16)
        dst = self.rng.choice((src, src // 2 & ~15,
                               self.rng.randrange(0, BUFFER - 127, 16)))
        self.load_imm(base, src)
        self.emit(self.enc.one("ADD", "R_R", [base, BASE]))
        self.load_imm(delta, (dst - src) & 0xffffffff)
        self.emit(0x0200 | (base << 4) | delta, comment="copy565.w")

    def word_op(self):
        """divremu.w, clz.w, ctz.w, crc32.w and the pixel instructions."""
        rd = self.rng.choice(WRITABLE)
        base, sources = self.rng.choice((
            (0x0700, (12, 14)), (0x0300, (8, 9)), (0x0300, (13, 15)),
            (0x0100, (10, 11)), (0x0100, (14, 15)), (0x0200, (14, 15))))
        rs = self.rng.choice(sources)
        if base == 0x0700 and rs == 12 and self.rng.random() < 0.7:
            self.load_imm(12, self.rng.getrandbits(32) >>
                          self.rng.randrange(33))
        self.emit(base | (rs << 4) | rd, comment="word op")

    def single(self):
        """The bits of a binary32 value, special and nearby ones included."""
        exponent = self.rng.choice((0, 0, 1, 2, 126, 127, 128, 149, 150, 151,
                                    157, 158, 159, 253, 254, 255, 255,
                                    self.rng.randrange(256)))
        fraction = self.rng.choice((0, 0, 1, 0x3fffff, 0x400000, 0x7fffff,
                                    self.rng.getrandbits(23)))
        return self.rng.getrandbits(1) << 31 | exponent << 23 | fraction

    def double(self):
        """The bits of a binary64 value, as for single()."""
        top = self.rng.choice((0, 0, 1, 2, 52, 53, 1022, 1023, 1024, 1053,
                               1054, 1055, 1075, 2045, 2046, 2047, 2047,
                               872, 873, 874, 896, 897, 1150, 1151,
                               self.rng.randrange(1000, 1060),
                               self.rng.randrange(2048)))
        fraction = self.rng.choice((0, 0, 1, (1 << 51) - 1, 1 << 51,
                                    (1 << 52) - 1, 1 << 28, 3 << 28,
                                    self.rng.getrandbits(52)))
        return self.rng.getrandbits(1) << 63 | top << 52 | fraction

    def load_double(self, pair):
        value = self.double()
        self.load_imm(pair, value & 0xffffffff)
        self.load_imm(pair + 1, value >> 32)

    def fpu(self):
        pairs = range(0, 12, 2)
        kind = self.rng.random()
        fresh = self.rng.random() < 0.7
        if kind < 0.45:                 # binary64 arithmetic and compare
            rd, rs = self.rng.choice(pairs), self.rng.choice(pairs)
            if fresh:
                self.load_double(rd)
                if self.rng.random() < 0.8:
                    self.load_double(rs)
            insn = 0xE000 | self.rng.randrange(5) << 8 | rs << 4 | rd
        elif kind < 0.7:                # binary32 arithmetic and compare
            op = self.rng.randrange(5)
            rd = self.rng.choice(WRITABLE)
            rs = self.rng.choice(WRITABLE if op == 4 else (6, 7))
            if fresh:
                self.load_imm(rd, self.single())
                if self.rng.random() < 0.8:
                    self.load_imm(rs, self.single())
            insn = (0xE500 if op == 4 else op << 8) | rs << 4 | rd
        elif kind < 0.8:                # itof.s, ftoi.s
            rd = self.rng.choice(WRITABLE)
            if fresh:
                self.load_imm(rd, self.single())
            insn = 0x0120 | self.rng.getrandbits(1) << 4 | rd
        elif kind < 0.9:                # itof.d, utof.d, fcvt.d.s
            rs = self.rng.choice(WRITABLE)
            if fresh:
                self.load_imm(rs, self.single())
            insn = (0xE000 | self.rng.choice((8, 9, 12)) << 8 | rs << 4 |
                    self.rng.choice(pairs))
        else:                           # ftoi.d, ftou.d, fcvt.s.d
            rs = self.rng.choice(pairs)
            if fresh:
                self.load_double(rs)
            insn = (0xE000 | self.rng.choice((10, 11, 13)) << 8 | rs << 4 |
                    self.rng.choice(WRITABLE))
        if self.rng.random() < 0.15:    # in a delay slot
            self.emit(self.enc.one(self.rng.choice(JR) + "_D", "I", [3]),
                      insn, self.simple())
        else:
            self.emit(insn, comment="fpu")

    def atomic(self):
        r = self.rng.random()
        rx = self.rng.choice(WRITABLE)
        pair = self.rng.choice(range(0, 12, 2))
        if r < 0.2:
            self.emit(0xAF00 | (BASE << 4) | rx, comment="ll.w")
        elif r < 0.4:
            self.emit(0x0500 | (BASE << 4) | rx, comment="sc.w")
        elif r < 0.6:
            self.emit(0xEE00 | (BASE << 4) | pair, comment="ll.d")
        elif r < 0.8:
            self.emit(0xEF00 | (BASE << 4) | pair, comment="sc.d")
        else:
            self.emit(0x0330, comment="fence")

    def generate(self, count):
        for r in WRITABLE:
            self.load_imm(r, self.rng.getrandbits(32))
        kinds = [(self.alu_rr, 30), (self.alu_ri, 20), (self.memory_base, 10),
                 (self.memory_sp, 8), (self.bit, 5), (self.sreg, 6),
                 (self.psr, 4), (self.stack, 4), (self.branch, 8),
                 (self.atomic, 5), (self.align, 4), (self.fill, 3), (self.copy_line, 4),
                 (self.fpu, 15), (self.word_op, 6), (self.copy565, 2)]
        funcs = [k for k, _ in kinds]
        weights = [w for _, w in kinds]
        for _ in range(count):
            self.rng.choices(funcs, weights)[0]()
            if self.rng.random() < 0.01:
                r = self.rng.choice(WRITABLE)
                self.load_imm(r, self.rng.getrandbits(32))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--count", type=int, default=100000)
    ap.add_argument("forms_h")
    ap.add_argument("pe_valid_h")
    args = ap.parse_args()

    enc = Encodings(*load_tables(args.forms_h, args.pe_valid_h))
    gen = Generator(enc, random.Random(args.seed))
    gen.generate(args.count)

    w = sys.stdout.write
    w(f"/* fuzz.py --seed {args.seed} --count {args.count} */\n")
    w("\t.text\n\t.balign 2\n\t.globl fuzz\n\t.type fuzz,@function\nfuzz:\n")
    w("\tpushn %r3\n")
    w(f"\tsub %sp,{FRAME_WORDS}\n")
    w("\tld.w %r13,%r6\n\tld.w %r14,%r6\n")
    for halfwords, comment in gen.out:
        line = "\t.short " + ",".join(f"0x{h:04x}" for h in halfwords)
        w(line + (f"\t/* {comment} */" if comment else "") + "\n")
    w(f"\tadd %sp,{FRAME_WORDS}\n")
    w("\tpopn %r3\n\tret\n")
    w("\t.size fuzz,.-fuzz\n")
    w("\t.section .note.GNU-stack,\"\",@progbits\n")


if __name__ == "__main__":
    main()
