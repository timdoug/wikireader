//===-- C33InstrFormats.td - C33 instruction formats -------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Every C33 instruction is one 16-bit word.  A wider immediate comes from up
// to two ext words before it; those sequences are the multi-word pseudos at
// the end of C33InstrInfo.td, and the code emitter writes their words.
//
//===----------------------------------------------------------------------===//

class C33Inst<dag outs, dag ins, string asmstr, list<dag> pattern>
    : Instruction {
  field bits<16> Inst;
  field bits<16> SoftFail = 0;

  let Namespace = "C33";
  let DecoderNamespace = "C33";
  let Size = 2;
  dag OutOperandList = outs;
  dag InOperandList = ins;
  let AsmString = asmstr;
  let Pattern = pattern;
}

// No operands: the whole word is the opcode.
class FNone<bits<16> op, string asmstr, list<dag> pattern = []>
    : C33Inst<(outs), (ins), asmstr, pattern> {
  let Inst = op;
}

// One register in bits 3:0.
class FR<bits<12> op, dag outs, dag ins, string asmstr,
         list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<4> r;
  let Inst{15-4} = op;
  let Inst{3-0} = r;
}

// Two registers: the destination (or first operand) in bits 3:0, the source
// in bits 7:4.
class FRR<bits<8> op, dag outs, dag ins, string asmstr,
          list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<4> rd;
  bits<4> rs;
  let Inst{15-8} = op;
  let Inst{7-4} = rs;
  let Inst{3-0} = rd;
}

// The instructions of the extended core. In some, bits of a register field belong
// to the opcode, and the operand class lists the registers that agree with
// them; the decoder functions add the fixed bits back.
class FXRR<bits<8> op, dag outs, dag ins, string asmstr,
           list<dag> pattern = []>
    : FRR<op, outs, ins, asmstr, pattern> {
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
// rs{3-1} fixed: one of two registers.
class FXRR2<bits<8> op, bits<3> hi, dag outs, dag ins, string asmstr,
            list<dag> pattern = []>
    : FXRR<op, outs, ins, asmstr, pattern> {
  let Inst{7-5} = hi;
  let Inst{4} = rs{0};
}
// rs{3}, rs{2} and rs{0} fixed.
class FXRR3<bits<8> op, bit lo, dag outs, dag ins, string asmstr,
            list<dag> pattern = []>
    : FXRR<op, outs, ins, asmstr, pattern> {
  let Inst{7-6} = 0b11;
  let Inst{5} = rs{1};
  let Inst{4} = lo;
}
class FXR<bits<12> op, dag outs, dag ins, string asmstr,
          list<dag> pattern = []>
    : FR<op, outs, ins, asmstr, pattern> {
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
class FXNone<bits<16> op, string asmstr, list<dag> pattern = []>
    : FNone<op, asmstr, pattern> {
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}

// A register in bits 3:0 and a 6-bit immediate in bits 9:4.
class FRI6<bits<6> op, dag outs, dag ins, string asmstr,
           list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<4> rd;
  bits<6> imm;
  let Inst{15-10} = op;
  let Inst{9-4} = imm;
  let Inst{3-0} = rd;
}

// A register in bits 3:0 and a 4-bit immediate in bits 7:4.
class FRI4<bits<8> op, dag outs, dag ins, string asmstr,
           list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<4> rd;
  bits<4> imm;
  let Inst{15-8} = op;
  let Inst{7-4} = imm;
  let Inst{3-0} = rd;
}

// add/sub %sp,imm10: the immediate counts words.
class FSPI10<bits<6> op, dag outs, dag ins, string asmstr,
             list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<10> imm;
  let Inst{15-10} = op;
  let Inst{9-0} = imm;
}

// PC-relative: an 8-bit signed displacement in halfwords.
class FB8<bits<8> op, dag outs, dag ins, string asmstr,
          list<dag> pattern = []>
    : C33Inst<outs, ins, asmstr, pattern> {
  bits<8> disp;
  let Inst{15-8} = op;
  let Inst{7-0} = disp;
}

// The same with ext words before it, one or two, for a 22-bit or 32-bit
// displacement: gas's sjr/xjr, sjp/xjp and scall/xcall.  The code emitter
// writes the ext words; Inst is the final word.
class FB8X<bits<8> op, int words, dag outs, dag ins, string asmstr>
    : FB8<op, outs, ins, asmstr, []> {
  let Size = !mul(words, 2);
  let isAsmParserOnly = 1;
}

// bit operations on a byte in memory: [%rb] in bits 7:4, bit number in 2:0.
class FBit<bits<8> op, dag ins, string asmstr>
    : C33Inst<(outs), ins, asmstr, []> {
  bits<4> rb;
  bits<3> imm;
  let Inst{15-8} = op;
  let Inst{7-4} = rb;
  let Inst{3} = 0;
  let Inst{2-0} = imm;
}

// An immediate in the low bits of an otherwise fixed word.
class FImm2<bits<14> op, dag ins, string asmstr>
    : C33Inst<(outs), ins, asmstr, []> {
  bits<2> imm;
  let Inst{15-2} = op;
  let Inst{1-0} = imm;
}
class FImm5<bits<11> op, dag ins, string asmstr>
    : C33Inst<(outs), ins, asmstr, []> {
  bits<5> imm;
  let Inst{15-5} = op;
  let Inst{4-0} = imm;
}
class FImm6<bits<10> op, dag ins, string asmstr>
    : C33Inst<(outs), ins, asmstr, []> {
  bits<6> imm;
  let Inst{15-6} = op;
  let Inst{5-0} = imm;
}

// ext imm13.
class FExt<dag ins, string asmstr>
    : C33Inst<(outs), ins, asmstr, []> {
  bits<13> imm;
  let Inst{15-13} = 0b110;
  let Inst{12-0} = imm;
}

// Pseudos are expanded before emission: C33AsmPrinter turns each into the
// ext words and base instruction it stands for.
class C33Pseudo<dag outs, dag ins, list<dag> pattern = []>
    : C33Inst<outs, ins, "", pattern> {
  let isPseudo = 1;
  let isCodeGenOnly = 1;
  let Size = 0;
}
