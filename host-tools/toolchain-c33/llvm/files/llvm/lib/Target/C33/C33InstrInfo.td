//===-- C33InstrInfo.td - C33 instructions -----------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The PE core's instructions, encoded as objdump decodes every 16-bit word
// with -mc33pe, followed by the code generator's pseudos.
//
//===----------------------------------------------------------------------===//

include "C33InstrFormats.td"

//===----------------------------------------------------------------------===//
// Target nodes
//===----------------------------------------------------------------------===//

def SDT_C33CallSeqStart : SDCallSeqStart<[SDTCisVT<0, i32>,
                                          SDTCisVT<1, i32>]>;
def SDT_C33CallSeqEnd   : SDCallSeqEnd<[SDTCisVT<0, i32>,
                                        SDTCisVT<1, i32>]>;
def SDT_C33Call         : SDTypeProfile<0, -1, [SDTCisVT<0, iPTR>]>;
def SDT_C33Cmp          : SDTypeProfile<0, 2, [SDTCisSameAs<0, 1>,
                                               SDTCisInt<0>]>;
def SDT_C33BrCC         : SDTypeProfile<0, 2, [SDTCisVT<0, OtherVT>,
                                               SDTCisVT<1, i32>]>;
def SDT_C33SelectCC     : SDTypeProfile<1, 3, [SDTCisSameAs<0, 1>,
                                               SDTCisSameAs<1, 2>,
                                               SDTCisVT<3, i32>]>;
def SDT_C33Wrapper      : SDTypeProfile<1, 1, [SDTCisSameAs<0, 1>,
                                               SDTCisPtrTy<0>]>;

def callseq_start : SDNode<"ISD::CALLSEQ_START", SDT_C33CallSeqStart,
                           [SDNPHasChain, SDNPOutGlue]>;
def callseq_end   : SDNode<"ISD::CALLSEQ_END", SDT_C33CallSeqEnd,
                           [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;

def C33call     : SDNode<"C33ISD::CALL", SDT_C33Call,
                         [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue,
                          SDNPVariadic]>;
def C33tailcall : SDNode<"C33ISD::TAIL_CALL", SDT_C33Call,
                         [SDNPHasChain, SDNPOptInGlue, SDNPVariadic]>;
def C33ret      : SDNode<"C33ISD::RET_GLUE", SDTNone,
                         [SDNPHasChain, SDNPOptInGlue, SDNPVariadic]>;
def C33cmp      : SDNode<"C33ISD::CMP", SDT_C33Cmp, [SDNPOutGlue]>;
def C33brcc     : SDNode<"C33ISD::BR_CC", SDT_C33BrCC,
                         [SDNPHasChain, SDNPInGlue]>;
def C33selectcc : SDNode<"C33ISD::SELECT_CC", SDT_C33SelectCC,
                         [SDNPInGlue]>;
// The same flags from two binary32 or binary64 values: an unordered pair sets
// them for ne, ugt, uge, ult and ule.
def SDT_C33FCmp : SDTypeProfile<0, 2, [SDTCisSameAs<0, 1>, SDTCisFP<0>]>;
def C33fcmp     : SDNode<"C33ISD::FCMP", SDT_C33FCmp, [SDNPOutGlue]>;
// A binary64 value from two words, low first, and back.
def C33buildf64 : SDNode<"C33ISD::BUILD_F64",
                         SDTypeProfile<1, 2, [SDTCisVT<0, f64>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, i32>]>>;
def C33splitf64 : SDNode<"C33ISD::SPLIT_F64",
                         SDTypeProfile<2, 1, [SDTCisVT<0, i32>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, f64>]>>;
def C33fence    : SDNode<"C33ISD::FENCE", SDTNone, [SDNPHasChain]>;
// %tp, and the address of __dp.
def C33threadptr : SDNode<"C33ISD::THREAD_POINTER",
                          SDTypeProfile<1, 0, [SDTCisVT<0, i32>]>>;
// C33 Linux ELF: any address in the module, the data pointer plus the
// 32-bit offset of the symbol from __dp.
def C33dpfar    : SDNode<"C33ISD::DPFAR",
                         SDTypeProfile<1, 2, [SDTCisVT<0, i32>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, i32>]>>;
// An absolute symbol address.
def C33wrapper  : SDNode<"C33ISD::WRAPPER", SDT_C33Wrapper>;
// FDPIC: the word of a .data pool, at its offset from the data pointer, that
// holds a symbol's address (or a function's descriptor: kind 1).
def C33pool     : SDNode<"C33ISD::POOL",
                         SDTypeProfile<1, 3, [SDTCisVT<0, i32>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, i32>, SDTCisVT<3, i32>]>>;
// FDPIC: the address of a pool entry, for __tls_get_addr's argument.
def C33pooladdr : SDNode<"C33ISD::POOLADDR",
                         SDTypeProfile<1, 3, [SDTCisVT<0, i32>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, i32>, SDTCisVT<3, i32>]>>;
// FDPIC: the address of the module's own writable data, the data pointer
// plus the symbol's offset from __dp.
def C33dpaddr   : SDNode<"C33ISD::DPADDR",
                         SDTypeProfile<1, 2, [SDTCisVT<0, i32>, SDTCisVT<1, i32>,
                                              SDTCisVT<2, i32>]>>;

//===----------------------------------------------------------------------===//
// Operands
//===----------------------------------------------------------------------===//

class ImmAsmOperand<string name> : AsmOperandClass {
  let Name = name;
  let RenderMethod = "addImmOperands";
  let DiagnosticType = "Invalid" # name;
}

class C33ImmLeaf<string name, code pred, SDNodeXForm xform = NOOP_SDNodeXForm>
    : Operand<i32>, ImmLeaf<i32, pred, xform> {
  let ParserMatchClass = ImmAsmOperand<name>;
  let DecoderMethod = "decode" # name;
  let PrintMethod = "printImm";
}

def simm6   : C33ImmLeaf<"SImm6", [{ return isInt<6>(Imm); }]> {
  let EncoderMethod = "getImmOpValue";
}
def uimm6   : C33ImmLeaf<"UImm6", [{ return isUInt<6>(Imm); }]>;
// The imm6 of add and sub: also dpoff_l(sym).
def AddImmAsmOperand : AsmOperandClass {
  let Name = "AddImm";
  let RenderMethod = "addExprOperands";
  let DiagnosticType = "InvalidUImm6";
}
def addimm  : Operand<i32>, ImmLeaf<i32, [{ return isUInt<6>(Imm); }]> {
  let ParserMatchClass = AddImmAsmOperand;
  let EncoderMethod = "getAddImmOpValue";
  let DecoderMethod = "decodeUImm6";
  let PrintMethod = "printImm";
}
def uimm4   : C33ImmLeaf<"UImm4", [{ return isUInt<4>(Imm); }]>;
def uimm3   : C33ImmLeaf<"UImm3", [{ return isUInt<3>(Imm); }]>;
def uimm2   : C33ImmLeaf<"UImm2", [{ return isUInt<2>(Imm); }]>;
def uimm5   : C33ImmLeaf<"UImm5", [{ return isUInt<5>(Imm); }]>;
def uimm10  : C33ImmLeaf<"UImm10", [{ return isUInt<10>(Imm); }]>;

// A shift by 16 to 31: the PE core encodes the amount minus 16.
def uimm5hi : C33ImmLeaf<"UImm5Hi", [{ return Imm >= 16 && Imm <= 31; }]> {
  let EncoderMethod = "getShiftHiOpValue";
}

// Negated small constants, for add/sub of a negative immediate.
def NegImm : SDNodeXForm<imm, [{
  return CurDAG->getTargetConstant(-N->getSExtValue(), SDLoc(N), MVT::i32);
}]>;
def uimm6neg : ImmLeaf<i32, [{ return Imm < 0 && isUInt<6>(-Imm); }]>;

// ext imm13: printed and parsed as the raw 13-bit field, or as a symbol with
// a relocation operator.
def Imm13AsmOperand : AsmOperandClass {
  let Name = "ExtImm";
  let RenderMethod = "addExprOperands";
  let DiagnosticType = "InvalidExtImm";
}
def extimm : Operand<i32> {
  let ParserMatchClass = Imm13AsmOperand;
  let EncoderMethod = "getExtOpValue";
  let DecoderMethod = "decodeUImm13";
  let PrintMethod = "printImm";
}

// The low six bits of ld.w %rd,sign6, which may be a symbol's @l.
def LdImmAsmOperand : AsmOperandClass {
  let Name = "LdImm";
  let RenderMethod = "addExprOperands";
  let DiagnosticType = "InvalidSImm6";
}
def ldimm : Operand<i32> {
  let ParserMatchClass = LdImmAsmOperand;
  let EncoderMethod = "getLdImmOpValue";
  let DecoderMethod = "decodeSImm6";
  let PrintMethod = "printImm";
}

// PC-relative targets: a branch, jump or call in halfwords.
def BrTargetAsmOperand : AsmOperandClass {
  let Name = "BrTarget";
  let RenderMethod = "addExprOperands";
}
def brtarget : Operand<OtherVT> {
  let ParserMatchClass = BrTargetAsmOperand;
  let EncoderMethod = "getPCRelOpValue";
  let DecoderMethod = "decodePCRel8";
  let OperandType = "OPERAND_PCREL";
}
def calltarget : Operand<iPTR> {
  let ParserMatchClass = BrTargetAsmOperand;
  let EncoderMethod = "getPCRelOpValue";
  let DecoderMethod = "decodePCRel8";
  let OperandType = "OPERAND_PCREL";
}

// Memory operands of the code generator's pseudos: a base and an offset.
def addr : ComplexPattern<iPTR, 2, "SelectAddr", [frameindex], []>;
def memri : Operand<i32> {
  let MIOperandInfo = (ops GPRSP, i32imm);
  let PrintMethod = "printMemOperand";
}

//===----------------------------------------------------------------------===//
// Register moves and immediates
//===----------------------------------------------------------------------===//

let hasSideEffects = 0 in {
let isMoveReg = 1, isAsCheapAsAMove = 1 in
def MOVrr : FRR<0x2e, (outs GPR:$rd), (ins GPR:$rs), "ld.w\t$rd, $rs">;

let isMoveImm = 1, isReMaterializable = 1, isAsCheapAsAMove = 1 in
def LDI : FRI6<0b011011, (outs GPR:$rd), (ins ldimm:$imm),
               "ld.w\t$rd, $imm">;
}

// The special registers.
let hasSideEffects = 1 in {
def LDsr : C33Inst<(outs GPR:$rd), (ins SPR:$ss), "ld.w\t$rd, $ss", []> {
  bits<4> rd;
  bits<4> ss;
  let Inst{15-8} = 0xa4;
  let Inst{7-4} = ss;
  let Inst{3-0} = rd;
}
def STsr : C33Inst<(outs SPRW:$sd), (ins GPR:$rs), "ld.w\t$sd, $rs", []> {
  bits<4> sd;
  bits<4> rs;
  let Inst{15-8} = 0xa0;
  let Inst{7-4} = rs;
  let Inst{3-0} = sd;
}
}

//===----------------------------------------------------------------------===//
// Arithmetic and logic.  Every one of these updates the flags.
//===----------------------------------------------------------------------===//

let Defs = [PSR], hasSideEffects = 0 in {
let Constraints = "$src = $rd" in {
  multiclass ALU<string asm, bits<8> rrop, bits<6> riop, SDNode node,
                 Operand immop> {
    def rr : FRR<rrop, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
                 asm # "\t$rd, $rs",
                 [(set GPR:$rd, (node GPR:$src, GPR:$rs))]>;
    def ri : FRI6<riop, (outs GPR:$rd), (ins GPR:$src, immop:$imm),
                  asm # "\t$rd, $imm",
                  [(set GPR:$rd, (node GPR:$src, immop:$imm))]>;
  }
}

let isCommutable = 1 in
defm ADD : ALU<"add", 0x22, 0b011000, add, addimm>;
defm SUB : ALU<"sub", 0x26, 0b011001, sub, addimm>;
let isCommutable = 1 in {
defm AND : ALU<"and", 0x32, 0b011100, and, simm6>;
defm OR  : ALU<"or",  0x36, 0b011101, or,  simm6>;
defm XOR : ALU<"xor", 0x3a, 0b011110, xor, simm6>;
}

def NOTrr : FRR<0x3e, (outs GPR:$rd), (ins GPR:$rs), "not\t$rd, $rs",
                [(set GPR:$rd, (not GPR:$rs))]>;
def NOTri : FRI6<0b011111, (outs GPR:$rd), (ins simm6:$imm),
                 "not\t$rd, $imm", []>;

let isCompare = 1 in {
def CMPrr : FRR<0x2a, (outs), (ins GPR:$rd, GPR:$rs), "cmp\t$rd, $rs",
                [(C33cmp GPR:$rd, GPR:$rs)]>;
def CMPri : FRI6<0b011010, (outs), (ins GPR:$rd, simm6:$imm),
                 "cmp\t$rd, $imm", [(C33cmp GPR:$rd, simm6:$imm)]>;
}

let Uses = [PSR], Constraints = "$src = $rd" in {
def ADCrr : FRR<0xb8, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
                "adc\t$rd, $rs", []>;
def SBCrr : FRR<0xbc, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
                "sbc\t$rd, $rs", []>;
}

// Shifts and rotates: by a register's low five bits, by 0-15, or by 16-31.
let Constraints = "$src = $rd" in
multiclass Shift<string asm, bits<8> rrop, bits<8> riop, bits<8> hiop,
                 SDNode node> {
  def rr : FRR<rrop, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
               asm # "\t$rd, $rs",
               [(set GPR:$rd, (node GPR:$src, GPR:$rs))]>;
  def ri : FRI4<riop, (outs GPR:$rd), (ins GPR:$src, uimm4:$imm),
                asm # "\t$rd, $imm",
                [(set GPR:$rd, (node GPR:$src, uimm4:$imm))]>;
  def rihi : FRI4<hiop, (outs GPR:$rd), (ins GPR:$src, uimm5hi:$imm),
                  asm # "\t$rd, $imm",
                  [(set GPR:$rd, (node GPR:$src, uimm5hi:$imm))]>;
}

defm SRL : Shift<"srl", 0x89, 0x88, 0x23, srl>;
defm SLL : Shift<"sll", 0x8d, 0x8c, 0x27, shl>;
defm SRA : Shift<"sra", 0x91, 0x90, 0x2b, sra>;
defm RR  : Shift<"rr",  0x99, 0x98, 0x33, rotr>;
defm RL  : Shift<"rl",  0x9d, 0x9c, 0x37, rotl>;
// sla is sll, defined for the assembler and disassembler only.
let Constraints = "$src = $rd", isCodeGenOnly = 0 in {
def SLArr : FRR<0x95, (outs GPR:$rd), (ins GPR:$src, GPR:$rs), "sla\t$rd, $rs">;
def SLAri : FRI4<0x94, (outs GPR:$rd), (ins GPR:$src, uimm4:$imm),
                 "sla\t$rd, $imm">;
def SLArihi : FRI4<0x2f, (outs GPR:$rd), (ins GPR:$src, uimm5hi:$imm),
                   "sla\t$rd, $imm">;
}
} // Defs = [PSR], hasSideEffects = 0

//===----------------------------------------------------------------------===//
// Sign and zero extension, byte swaps.  These leave the flags alone.
//===----------------------------------------------------------------------===//

let hasSideEffects = 0 in {
def LDBrr  : FRR<0xa1, (outs GPR:$rd), (ins GPR:$rs), "ld.b\t$rd, $rs",
                 [(set GPR:$rd, (sext_inreg GPR:$rs, i8))]>;
def LDUBrr : FRR<0xa5, (outs GPR:$rd), (ins GPR:$rs), "ld.ub\t$rd, $rs",
                 [(set GPR:$rd, (and GPR:$rs, 0xff))]>;
def LDHrr  : FRR<0xa9, (outs GPR:$rd), (ins GPR:$rs), "ld.h\t$rd, $rs",
                 [(set GPR:$rd, (sext_inreg GPR:$rs, i16))]>;
def LDUHrr : FRR<0xad, (outs GPR:$rd), (ins GPR:$rs), "ld.uh\t$rd, $rs",
                 [(set GPR:$rd, (and GPR:$rs, 0xffff))]>;
def SWAP   : FRR<0x92, (outs GPR:$rd), (ins GPR:$rs), "swap\t$rd, $rs",
                 [(set GPR:$rd, (bswap GPR:$rs))]>;
def SWAPH  : FRR<0x9a, (outs GPR:$rd), (ins GPR:$rs), "swaph\t$rd, $rs",
                 []>;
}

//===----------------------------------------------------------------------===//
// Multiplication into %ahr:%alr
//===----------------------------------------------------------------------===//

let Defs = [ALR, AHR], hasSideEffects = 0 in {
def MLTH  : FRR<0xa2, (outs), (ins GPR:$rd, GPR:$rs), "mlt.h\t$rd, $rs", []>;
def MLTUH : FRR<0xa6, (outs), (ins GPR:$rd, GPR:$rs), "mltu.h\t$rd, $rs", []>;
def MLTW  : FRR<0xaa, (outs), (ins GPR:$rd, GPR:$rs), "mlt.w\t$rd, $rs", []>;
def MLTUW : FRR<0xae, (outs), (ins GPR:$rd, GPR:$rs), "mltu.w\t$rd, $rs", []>;
}

//===----------------------------------------------------------------------===//
// Loads and stores of the base forms
//===----------------------------------------------------------------------===//

class FLdRB<bits<8> op, string asm>
    : C33Inst<(outs GPR:$rd), (ins GPR:$rb), asm # "\t$rd, [$rb]", []> {
  bits<4> rd;
  bits<4> rb;
  let Inst{15-8} = op;
  let Inst{7-4} = rb;
  let Inst{3-0} = rd;
  let mayLoad = 1;
}
class FLdRBInc<bits<8> op, string asm>
    : C33Inst<(outs GPR:$rd, GPR:$rb_wb), (ins GPR:$rb),
              asm # "\t$rd, [$rb]+", []> {
  bits<4> rd;
  bits<4> rb;
  let Inst{15-8} = op;
  let Inst{7-4} = rb;
  let Inst{3-0} = rd;
  let mayLoad = 1;
  let Constraints = "$rb = $rb_wb";
}
class FStRB<bits<8> op, string asm>
    : C33Inst<(outs), (ins GPR:$rs, GPR:$rb), asm # "\t[$rb], $rs", []> {
  bits<4> rs;
  bits<4> rb;
  let Inst{15-8} = op;
  let Inst{7-4} = rb;
  let Inst{3-0} = rs;
  let mayStore = 1;
}
class FStRBInc<bits<8> op, string asm>
    : C33Inst<(outs GPR:$rb_wb), (ins GPR:$rs, GPR:$rb),
              asm # "\t[$rb]+, $rs", []> {
  bits<4> rs;
  bits<4> rb;
  let Inst{15-8} = op;
  let Inst{7-4} = rb;
  let Inst{3-0} = rs;
  let mayStore = 1;
  let Constraints = "$rb = $rb_wb";
}
// [%sp+imm6]: the offset counts units of the access size.
class FLdSP<bits<6> op, string asm>
    : C33Inst<(outs GPR:$rd), (ins SPRegClass:$sp, uimm6:$imm),
              asm # "\t$rd, [${sp}+$imm]", []> {
  bits<0> sp;
  bits<4> rd;
  bits<6> imm;
  let Inst{15-10} = op;
  let Inst{9-4} = imm;
  let Inst{3-0} = rd;
  let mayLoad = 1;
}
class FStSP<bits<6> op, string asm>
    : C33Inst<(outs), (ins GPR:$rs, SPRegClass:$sp, uimm6:$imm),
              asm # "\t[${sp}+$imm], $rs", []> {
  bits<0> sp;
  bits<4> rs;
  bits<6> imm;
  let Inst{15-10} = op;
  let Inst{9-4} = imm;
  let Inst{3-0} = rs;
  let mayStore = 1;
}

let hasSideEffects = 0 in {
def LDB_RB   : FLdRB<0x20, "ld.b">;
def LDUB_RB  : FLdRB<0x24, "ld.ub">;
def LDH_RB   : FLdRB<0x28, "ld.h">;
def LDUH_RB  : FLdRB<0x2c, "ld.uh">;
def LDW_RB   : FLdRB<0x30, "ld.w">;
def LDB_RBI  : FLdRBInc<0x21, "ld.b">;
def LDUB_RBI : FLdRBInc<0x25, "ld.ub">;
def LDH_RBI  : FLdRBInc<0x29, "ld.h">;
def LDUH_RBI : FLdRBInc<0x2d, "ld.uh">;
def LDW_RBI  : FLdRBInc<0x31, "ld.w">;
def STB_RB   : FStRB<0x34, "ld.b">;
def STH_RB   : FStRB<0x38, "ld.h">;
def STW_RB   : FStRB<0x3c, "ld.w">;
def STB_RBI  : FStRBInc<0x35, "ld.b">;
def STH_RBI  : FStRBInc<0x39, "ld.h">;
def STW_RBI  : FStRBInc<0x3d, "ld.w">;
def LDB_SP   : FLdSP<0b010000, "ld.b">;
def LDUB_SP  : FLdSP<0b010001, "ld.ub">;
def LDH_SP   : FLdSP<0b010010, "ld.h">;
def LDUH_SP  : FLdSP<0b010011, "ld.uh">;
def LDW_SP   : FLdSP<0b010100, "ld.w">;
def STB_SP   : FStSP<0b010101, "ld.b">;
def STH_SP   : FStSP<0b010110, "ld.h">;
def STW_SP   : FStSP<0b010111, "ld.w">;
}

// The stack pointer.
let Defs = [SP], Uses = [SP], hasSideEffects = 0 in {
def ADDSP : FSPI10<0b100000, (outs), (ins SPRegClass:$sp, uimm10:$imm),
                   "add\t$sp, $imm"> {
  bits<0> sp;
}
def SUBSP : FSPI10<0b100001, (outs), (ins SPRegClass:$sp, uimm10:$imm),
                   "sub\t$sp, $imm"> {
  bits<0> sp;
}
}

let Defs = [SP], Uses = [SP], hasSideEffects = 0 in {
let mayStore = 1 in {
def PUSH  : FR<0x001, (outs), (ins GPR:$r), "push\t$r">;
def PUSHN : FR<0x020, (outs), (ins GPR:$r), "pushn\t$r">;
def PUSHS : FR<0x009, (outs), (ins SPR:$r), "pushs\t$r">;
}
let mayLoad = 1 in {
def POP  : FR<0x005, (outs GPR:$r), (ins), "pop\t$r">;
def POPN : FR<0x024, (outs), (ins GPR:$r), "popn\t$r">;
def POPS : FR<0x00d, (outs SPR:$r), (ins), "pops\t$r">;
}
}

//===----------------------------------------------------------------------===//
// Branches, jumps and calls
//===----------------------------------------------------------------------===//

// Conditional branches, one per condition.  The condition codes in
// C33InstrInfo.h index this list.
let isBranch = 1, isTerminator = 1, Uses = [PSR], hasSideEffects = 0 in {
  multiclass Bcc<string cc, bits<8> op> {
    def "" : FB8<op, (outs), (ins brtarget:$disp), "jr" # cc # "\t$disp">;
    def _X1 : FB8X<op, 2, (outs), (ins brtarget:$disp), "sjr" # cc # "\t$disp">;
    def _X2 : FB8X<op, 3, (outs), (ins brtarget:$disp), "xjr" # cc # "\t$disp">;
    let hasDelaySlot = 1 in {
    def _D : FB8<!add(op, 1), (outs), (ins brtarget:$disp),
                 "jr" # cc # ".d\t$disp">;
    def _D_X1 : FB8X<!add(op, 1), 2, (outs), (ins brtarget:$disp),
                     "sjr" # cc # ".d\t$disp">;
    def _D_X2 : FB8X<!add(op, 1), 3, (outs), (ins brtarget:$disp),
                     "xjr" # cc # ".d\t$disp">;
    }
  }
}
defm JRGT  : Bcc<"gt",  0x08>;
defm JRGE  : Bcc<"ge",  0x0a>;
defm JRLT  : Bcc<"lt",  0x0c>;
defm JRLE  : Bcc<"le",  0x0e>;
defm JRUGT : Bcc<"ugt", 0x10>;
defm JRUGE : Bcc<"uge", 0x12>;
defm JRULT : Bcc<"ult", 0x14>;
defm JRULE : Bcc<"ule", 0x16>;
defm JREQ  : Bcc<"eq",  0x18>;
defm JRNE  : Bcc<"ne",  0x1a>;

let isBranch = 1, isTerminator = 1, isBarrier = 1, hasSideEffects = 0 in {
def JP   : FB8<0x1e, (outs), (ins brtarget:$disp), "jp\t$disp", [(br bb:$disp)]>;
def JP_X1 : FB8X<0x1e, 2, (outs), (ins brtarget:$disp), "sjp\t$disp">;
def JP_X2 : FB8X<0x1e, 3, (outs), (ins brtarget:$disp), "xjp\t$disp">;
let hasDelaySlot = 1 in {
def JP_D : FB8<0x1f, (outs), (ins brtarget:$disp), "jp.d\t$disp">;
def JP_D_X1 : FB8X<0x1f, 2, (outs), (ins brtarget:$disp), "sjp.d\t$disp">;
def JP_D_X2 : FB8X<0x1f, 3, (outs), (ins brtarget:$disp), "xjp.d\t$disp">;
}
let isIndirectBranch = 1 in {
def JPr   : FR<0x068, (outs), (ins GPR:$r), "jp\t$r", [(brind GPR:$r)]>;
def JPRr  : FR<0x02c, (outs), (ins GPR:$r), "jpr\t$r">;
let hasDelaySlot = 1 in {
def JPr_D  : FR<0x078, (outs), (ins GPR:$r), "jp.d\t$r">;
def JPRr_D : FR<0x03c, (outs), (ins GPR:$r), "jpr.d\t$r">;
}
}
}

// Calls push the return address; the register mask added by LowerCall lists
// what they clobber.
let isCall = 1, Uses = [SP], Defs = [SP] in {
def CALL  : FB8<0x1c, (outs), (ins calltarget:$disp), "call\t$disp">;
def CALL_X1 : FB8X<0x1c, 2, (outs), (ins calltarget:$disp), "scall\t$disp">;
def CALL_X2 : FB8X<0x1c, 3, (outs), (ins calltarget:$disp), "xcall\t$disp">;
def CALLr : FR<0x060, (outs), (ins GPR:$r), "call\t$r", [(C33call GPR:$r)]>;
let hasDelaySlot = 1 in {
def CALL_D  : FB8<0x1d, (outs), (ins calltarget:$disp), "call.d\t$disp">;
def CALL_D_X1 : FB8X<0x1d, 2, (outs), (ins calltarget:$disp), "scall.d\t$disp">;
def CALL_D_X2 : FB8X<0x1d, 3, (outs), (ins calltarget:$disp), "xcall.d\t$disp">;
def CALLr_D : FR<0x070, (outs), (ins GPR:$r), "call.d\t$r">;
}
}

let isReturn = 1, isTerminator = 1, isBarrier = 1, Uses = [SP], Defs = [SP] in {
def RET   : FNone<0x0640, "ret", [(C33ret)]>;
let hasDelaySlot = 1 in
def RET_D : FNone<0x0740, "ret.d">;
def RETI  : FNone<0x04c0, "reti">;
def RETD  : FNone<0x0440, "retd">;
}

//===----------------------------------------------------------------------===//
// Bit operations, system and miscellaneous
//===----------------------------------------------------------------------===//

let hasSideEffects = 1, mayLoad = 1, mayStore = 1 in {
let Defs = [PSR] in
def BTST : FBit<0xa8, (ins GPR:$rb, uimm3:$imm), "btst\t[$rb], $imm">;
def BCLR : FBit<0xac, (ins GPR:$rb, uimm3:$imm), "bclr\t[$rb], $imm">;
def BSET : FBit<0xb0, (ins GPR:$rb, uimm3:$imm), "bset\t[$rb], $imm">;
def BNOT : FBit<0xb4, (ins GPR:$rb, uimm3:$imm), "bnot\t[$rb], $imm">;
}

let hasSideEffects = 1 in {
def NOP  : FNone<0x0000, "nop">;
def SLP  : FNone<0x0040, "slp">;
def HALT : FNone<0x0080, "halt">;
def BRK  : FNone<0x0400, "brk">;
def LDCF : FNone<0x01d0, "ld.cf">;
def INT  : FImm2<!srl(0x0480, 2), (ins uimm2:$imm), "int\t$imm">;
def DOC  : FImm6<!srl(0xbf00, 6), (ins uimm6:$imm), "do.c\t$imm">;
let Defs = [PSR], Uses = [PSR] in {
def PSRSET : FImm5<!srl(0xbf40, 5), (ins uimm5:$imm), "psrset\t$imm">;
def PSRCLR : FImm5<!srl(0xbf80, 5), (ins uimm5:$imm), "psrclr\t$imm">;
}
def LDCri : FRI4<0xb1, (outs GPR:$rd), (ins uimm4:$imm), "ld.c\t$rd, $imm">;
def LDCir : C33Inst<(outs), (ins uimm4:$imm, GPR:$rs), "ld.c\t$imm, $rs", []> {
  bits<4> imm;
  bits<4> rs;
  let Inst{15-8} = 0xb5;
  let Inst{7-4} = imm;
  let Inst{3-0} = rs;
}
}

// ext imm13.  Up to two of these before an instruction widen its immediate.
let hasSideEffects = 0 in
def EXT : FExt<(ins extimm:$imm), "ext\t$imm">;

//===----------------------------------------------------------------------===//
// The extended core (kv260/MMU.md). An ext word before any of these is
// undefined.
//===----------------------------------------------------------------------===//

let Constraints = "$src = $rd", hasSideEffects = 0 in {
// The bytes of a word at an unaligned address: rd and the word
// of the odd register shifted together.
foreach N = [1, 2, 3] in
def ALIGN#N : FXRR<!cond(!eq(N, 1) : 0x04, !eq(N, 2) : 0x06, true : 0x07),
                   (outs GPR:$rd), (ins GPR:$src, GPROdd:$rs),
                   "align"#N#"\t$rd, $rs"> {
  let Inst{7-5} = rs{3-1};
  let Inst{4} = 1;
}

// Unsigned division: the quotient in rd, the remainder in %alr. Division by
// zero gives 0 and rd.
let Defs = [ALR] in
def DIVREMUW : FXRR3<0x07, 0, (outs GPR:$rd), (ins GPR:$src, GPR12or14:$rs),
                     "divremu.w\t$rd, $rs">;
def BLEND565 : FXRR2<0x03, 0b100, (outs GPR:$rd), (ins GPR:$src, GPR8or9:$rs),
                     "blend565\t$rd, $rs">;
def ADDSATB  : FXRR3<0x03, 1, (outs GPR:$rd), (ins GPR:$src, GPR13or15:$rs),
                     "addsat.b\t$rd, $rs">;
def PACK565  : FXRR2<0x01, 0b101, (outs GPR:$rd), (ins GPR:$src, GPR10or11:$rs),
                     "pack565\t$rd, $rs">;
def CRC32W   : FXRR2<0x01, 0b111, (outs GPR:$rd), (ins GPR:$src, GPR14or15:$rs),
                     "crc32.w\t$rd, $rs">;
def CLZW : FXR<0x02e, (outs GPR:$r), (ins GPR:$src), "clz.w\t$r",
               [(set GPR:$r, (ctlz GPR:$src))]> {
  let Constraints = "$src = $r";
}
def CTZW : FXR<0x02f, (outs GPR:$r), (ins GPR:$src), "ctz.w\t$r",
               [(set GPR:$r, (cttz GPR:$src))]> {
  let Constraints = "$src = $r";
}

// Binary32, in place, with the second operand in %r6 or %r7.
class FArithS<bits<8> op, string asm, SDNode node>
    : FXRR2<op, 0b011, (outs GPRF32:$rd), (ins GPRF32:$src, GPR6or7:$rs),
            asm # "\t$rd, $rs",
            [(set GPRF32:$rd, (node GPRF32:$src, GPR6or7:$rs))]>;
// Commuting would put a tied operand where only %r6 and %r7 encode, so these
// are not commutable after instruction selection.
def FADDS : FArithS<0x00, "fadd.s", fadd>;
def FMULS : FArithS<0x02, "fmul.s", fmul>;
def FSUBS : FArithS<0x01, "fsub.s", fsub>;
def FDIVS : FArithS<0x03, "fdiv.s", fdiv>;

// Binary64, in register pairs.
class FArithD<bits<8> op, string asm, SDNode node>
    : FXRR<op, (outs DPR:$rd), (ins DPR:$src, DPR:$rs), asm # "\t$rd, $rs",
           [(set DPR:$rd, (node DPR:$src, DPR:$rs))]> {
  let Inst{7-5} = rs{3-1};
  let Inst{4} = 0;
  let Inst{3-1} = rd{3-1};
  let Inst{0} = 0;
}
let isCommutable = 1 in {
def FADDD : FArithD<0xe0, "fadd.d", fadd>;
def FMULD : FArithD<0xe2, "fmul.d", fmul>;
}
def FSUBD : FArithD<0xe1, "fsub.d", fsub>;
def FDIVD : FArithD<0xe3, "fdiv.d", fdiv>;
}

let hasSideEffects = 0 in {
let isCompare = 1, Defs = [PSR] in {
def FCMPS : FXRR<0xe5, (outs), (ins GPRF32:$rd, GPRF32:$rs),
                 "fcmp.s\t$rd, $rs", [(C33fcmp GPRF32:$rd, GPRF32:$rs)]>;
def FCMPD : FXRR<0xe4, (outs), (ins DPR:$rd, DPR:$rs),
                 "fcmp.d\t$rd, $rs", [(C33fcmp DPR:$rd, DPR:$rs)]> {
  let Inst{7-5} = rs{3-1};
  let Inst{4} = 0;
  let Inst{3-1} = rd{3-1};
  let Inst{0} = 0;
}
}

// Conversions into and out of binary64.
class FToD<bits<8> op, string asm, RegisterClass RC, SDNode node>
    : FXRR<op, (outs DPR:$rd), (ins RC:$rs), asm # "\t$rd, $rs",
           [(set DPR:$rd, (node RC:$rs))]> {
  let Inst{3-1} = rd{3-1};
  let Inst{0} = 0;
}
class FFromD<bits<8> op, string asm, RegisterClass RC, SDNode node>
    : FXRR<op, (outs RC:$rd), (ins DPR:$rs), asm # "\t$rd, $rs",
           [(set RC:$rd, (node DPR:$rs))]> {
  let Inst{7-5} = rs{3-1};
  let Inst{4} = 0;
}
def ITOFD  : FToD<0xe8, "itof.d", GPR, sint_to_fp>;
def UTOFD  : FToD<0xe9, "utof.d", GPR, uint_to_fp>;
def FTOID  : FFromD<0xea, "ftoi.d", GPR, fp_to_sint>;
def FTOUD  : FFromD<0xeb, "ftou.d", GPR, fp_to_uint>;
def FCVTDS : FToD<0xec, "fcvt.d.s", GPRF32, fpextend>;
def FCVTSD : FFromD<0xed, "fcvt.s.d", GPRF32, fpround>;
let Constraints = "$src = $r" in {
def ITOFS : FXR<0x012, (outs GPRF32:$r), (ins GPR:$src), "itof.s\t$r",
                [(set GPRF32:$r, (sint_to_fp GPR:$src))]>;
def FTOIS : FXR<0x013, (outs GPR:$r), (ins GPRF32:$src), "ftoi.s\t$r",
                [(set GPR:$r, (fp_to_sint GPRF32:$src))]>;
}
}

// A whole 16-byte line at a base, which moves on by 16: filled with a word,
// or copied from the address in the other register.
let hasSideEffects = 1, mayLoad = 1, mayStore = 1 in {
class FLine<bits<8> op, bits<3> hi, string asm, RegisterClass Base>
    : C33Inst<(outs Base:$rb_wb), (ins Base:$rb, GPR:$rs),
              asm # "\t[$rb]+, $rs", []> {
  bits<4> rb;
  bits<4> rs;
  let Inst{15-8} = op;
  let Inst{7-5} = hi;
  let Inst{4} = rb{0};
  let Inst{3-0} = rs;
  let Constraints = "$rb = $rb_wb";
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
def FILLW    : FLine<0xbf, 0b011, "fill.w", GPR6or7>;
def COPYW    : FLine<0xbf, 0b101, "copy.w", GPR10or11>;
def COPYUW   : FLine<0x03, 0b101, "copyu.w", GPR10or11>;
def COPY565W : FLine<0x02, 0b101, "copy565.w", GPR10or11>;

def LLW : C33Inst<(outs GPR:$rd), (ins GPR:$rb), "ll.w\t$rd, [$rb]", []> {
  bits<4> rd;
  bits<4> rb;
  let Inst{15-8} = 0xaf;
  let Inst{7-4} = rb;
  let Inst{3-0} = rd;
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
// Z set when the word is stored.
let Defs = [PSR] in
def SCW : C33Inst<(outs), (ins GPR:$rs, GPR:$rb), "sc.w\t$rs, [$rb]", []> {
  bits<4> rs;
  bits<4> rb;
  let Inst{15-8} = 0x05;
  let Inst{7-4} = rb;
  let Inst{3-0} = rs;
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
// Eight bytes, in a register pair.
def LLD : C33Inst<(outs DPR:$rd), (ins GPR:$rb), "ll.d\t$rd, [$rb]", []> {
  bits<4> rd;
  bits<4> rb;
  let Inst{15-8} = 0xee;
  let Inst{7-4} = rb;
  let Inst{3-1} = rd{3-1};
  let Inst{0} = 0;
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
let Defs = [PSR] in
def SCD : C33Inst<(outs), (ins DPR:$rs, GPR:$rb), "sc.d\t$rs, [$rb]", []> {
  bits<4> rs;
  bits<4> rb;
  let Inst{15-8} = 0xef;
  let Inst{7-4} = rb;
  let Inst{3-1} = rs{3-1};
  let Inst{0} = 0;
  let DecoderNamespace = "C33MMU";
  let Predicates = [HasMMU];
}
}

let hasSideEffects = 1 in {
def FENCE    : FXNone<0x0330, "fence", [(C33fence)]>;
def TLBIVA   : FXR<0x030, (outs), (ins GPR:$r), "tlbi.va\t$r">;
def TLBIASID : FXR<0x031, (outs), (ins GPR:$r), "tlbi.asid\t$r">;
def TLBIALL  : FXNone<0x0320, "tlbi.all">;
}

//===----------------------------------------------------------------------===//
// Code generator pseudos.  C33AsmPrinter expands each into the ext words and
// base instruction it stands for, choosing the shortest form.
//===----------------------------------------------------------------------===//

let Defs = [SP], Uses = [SP], hasSideEffects = 1 in {
def ADJCALLSTACKDOWN : C33Pseudo<(outs), (ins i32imm:$amt1, i32imm:$amt2),
                                 [(callseq_start timm:$amt1, timm:$amt2)]>;
def ADJCALLSTACKUP   : C33Pseudo<(outs), (ins i32imm:$amt1, i32imm:$amt2),
                                 [(callseq_end timm:$amt1, timm:$amt2)]>;
}

// Any 32-bit constant: ld.w %rd,sign6 with zero, one or two ext.
let isReMaterializable = 1, isAsCheapAsAMove = 1, isMoveImm = 1,
    hasSideEffects = 0 in
def LI : C33Pseudo<(outs GPR:$rd), (ins i32imm:$imm), [(set GPR:$rd, imm:$imm)]>;

// An absolute symbol address: ext sym@h, ext sym@m, ld.w %rd,sym@l.
let isReMaterializable = 1, isAsCheapAsAMove = 1, hasSideEffects = 0 in
def LA : C33Pseudo<(outs GPR:$rd), (ins i32imm:$sym), []>;

// FDPIC: ext doff_hi(pool); ext doff_lo(pool); ld.w %rd,[%dp], and
// ext doff_hi(sym); ext doff_lo(sym); add %rd,%dp (rd = dp + offset).
let isReMaterializable = 1, hasSideEffects = 0 in
def LDPOOL : C33Pseudo<(outs GPR:$rd), (ins GPR:$dp, i32imm:$sym, i32imm:$kind), []>;
let Defs = [PSR], hasSideEffects = 0 in {
def DPADD : C33Pseudo<(outs GPR:$rd), (ins GPR:$dp, i32imm:$sym), []>;
def POOLADD : C33Pseudo<(outs GPR:$rd), (ins GPR:$dp, i32imm:$sym, i32imm:$kind), []>;
}

// C33 Linux ELF: the address of __dp, from %pc, and an address from it.
let Defs = [PSR], hasSideEffects = 0 in {
let isReMaterializable = 1 in
def GETDP : C33Pseudo<(outs GPR:$rd), (ins), []>;
def DPFAR : C33Pseudo<(outs GPR:$rd), (ins GPR:$dp, i32imm:$sym), []>;
}
let isReMaterializable = 1, isAsCheapAsAMove = 1, hasSideEffects = 0 in
def LDTP : C33Pseudo<(outs GPR:$rd), (ins), [(set GPR:$rd, (C33threadptr))]>;

// Arithmetic with an immediate past the base form, through ext.
let Defs = [PSR], hasSideEffects = 0, Constraints = "$src = $rd" in {
def ADDrx : C33Pseudo<(outs GPR:$rd), (ins GPR:$src, i32imm:$imm),
                      [(set GPR:$rd, (add GPR:$src, imm:$imm))]>;
def SUBrx : C33Pseudo<(outs GPR:$rd), (ins GPR:$src, i32imm:$imm),
                      [(set GPR:$rd, (sub GPR:$src, imm:$imm))]>;
def ANDrx : C33Pseudo<(outs GPR:$rd), (ins GPR:$src, i32imm:$imm),
                      [(set GPR:$rd, (and GPR:$src, imm:$imm))]>;
def ORrx  : C33Pseudo<(outs GPR:$rd), (ins GPR:$src, i32imm:$imm),
                      [(set GPR:$rd, (or GPR:$src, imm:$imm))]>;
def XORrx : C33Pseudo<(outs GPR:$rd), (ins GPR:$src, i32imm:$imm),
                      [(set GPR:$rd, (xor GPR:$src, imm:$imm))]>;
}
let Defs = [PSR], hasSideEffects = 0 in
def CMPrx : C33Pseudo<(outs), (ins GPR:$rd, i32imm:$imm),
                      [(C33cmp GPR:$rd, imm:$imm)]>;

// Loads and stores at a base plus an offset: [%rb] with an unsigned ext
// displacement, or [%sp+imm6] scaled, or ext and a byte offset from %sp.
let mayLoad = 1, hasSideEffects = 0 in {
def LDB  : C33Pseudo<(outs GPR:$rd), (ins memri:$addr),
                     [(set GPR:$rd, (sextloadi8 addr:$addr))]>;
def LDUB : C33Pseudo<(outs GPR:$rd), (ins memri:$addr),
                     [(set GPR:$rd, (zextloadi8 addr:$addr))]>;
def LDH  : C33Pseudo<(outs GPR:$rd), (ins memri:$addr),
                     [(set GPR:$rd, (sextloadi16 addr:$addr))]>;
def LDUH : C33Pseudo<(outs GPR:$rd), (ins memri:$addr),
                     [(set GPR:$rd, (zextloadi16 addr:$addr))]>;
def LDW  : C33Pseudo<(outs GPR:$rd), (ins memri:$addr),
                     [(set GPR:$rd, (load addr:$addr))]>;
}
let mayStore = 1, hasSideEffects = 0 in {
def STB : C33Pseudo<(outs), (ins GPR:$rs, memri:$addr),
                    [(truncstorei8 GPR:$rs, addr:$addr)]>;
def STH : C33Pseudo<(outs), (ins GPR:$rs, memri:$addr),
                    [(truncstorei16 GPR:$rs, addr:$addr)]>;
def STW : C33Pseudo<(outs), (ins GPR:$rs, memri:$addr),
                    [(store GPR:$rs, addr:$addr)]>;
}

// Binary64, as two words.
let mayLoad = 1, hasSideEffects = 0 in
def LDD : C33Pseudo<(outs DPR:$rd), (ins memri:$addr),
                    [(set DPR:$rd, (load addr:$addr))]>;
let mayStore = 1, hasSideEffects = 0 in
def STD : C33Pseudo<(outs), (ins DPR:$rs, memri:$addr),
                    [(store DPR:$rs, addr:$addr)]>;

// The address of a frame object: %sp plus an offset.
let hasSideEffects = 0, Defs = [PSR] in
def FRAMEADDR : C33Pseudo<(outs GPR:$rd), (ins memri:$addr), []>;

// A conditional branch: one of the JRcc above once the condition is known.
let isBranch = 1, isTerminator = 1, Uses = [PSR], hasSideEffects = 0 in
def Bcc : C33Pseudo<(outs), (ins brtarget:$dst, i32imm:$cc),
                    [(C33brcc bb:$dst, timm:$cc)]>;

// A call to a symbol, with one or two ext words by the target's distance.
let isCall = 1, Uses = [SP], Defs = [SP] in
def CALLsym : C33Pseudo<(outs), (ins calltarget:$dst), []>;

// A tail call: a jump to a symbol or a register.
let isCall = 1, isTerminator = 1, isReturn = 1, isBarrier = 1,
    Uses = [SP] in {
def TAILJMP  : C33Pseudo<(outs), (ins calltarget:$dst), []>;
def TAILJMPr : C33Pseudo<(outs), (ins GPR:$r), []>;
}

// select: a branch around a move, made into blocks by EmitInstrWithCustomInserter.
let usesCustomInserter = 1, Uses = [PSR] in
def SELECT : C33Pseudo<(outs GPR:$rd), (ins GPR:$t, GPR:$f, i32imm:$cc),
                       [(set GPR:$rd, (C33selectcc GPR:$t, GPR:$f, timm:$cc))]>;

let usesCustomInserter = 1, Uses = [PSR], Predicates = [HasMMU] in {
def SELECT_S : C33Pseudo<(outs GPRF32:$rd),
                         (ins GPRF32:$t, GPRF32:$f, i32imm:$cc),
    [(set GPRF32:$rd, (C33selectcc GPRF32:$t, GPRF32:$f, timm:$cc))]>;
def SELECT_D : C33Pseudo<(outs DPR:$rd), (ins DPR:$t, DPR:$f, i32imm:$cc),
    [(set DPR:$rd, (C33selectcc DPR:$t, DPR:$f, timm:$cc))]>;
}

// Quotient and remainder: divremu.w, and ld.w from %alr if $r is live.
let Defs = [ALR], hasSideEffects = 0, Constraints = "$n = $q",
    Predicates = [HasMMU] in
def UDIVREM : C33Pseudo<(outs GPR:$q, GPR:$r), (ins GPR:$n, GPR12or14:$d),
    [(set GPR:$q, GPR:$r, (udivrem GPR:$n, GPR12or14:$d))]>;

// Multiplication through %ahr:%alr.
let Defs = [ALR, AHR], hasSideEffects = 0 in {
let isCommutable = 1 in {
def MUL   : C33Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b),
                      [(set GPR:$rd, (mul GPR:$a, GPR:$b))]>;
def MULHS : C33Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b),
                      [(set GPR:$rd, (mulhs GPR:$a, GPR:$b))]>;
def MULHU : C33Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b),
                      [(set GPR:$rd, (mulhu GPR:$a, GPR:$b))]>;
}
}

// Atomic operations on the single core: %psr saved in %r13, interrupts
// masked (psrclr 4 clears IE), the access, %psr restored (gcc/ABI.md,
// "Atomics").
let Defs = [PSR, R13], hasSideEffects = 1, mayLoad = 1, mayStore = 1,
    Predicates = [NoMMU] in {
let Constraints = "@earlyclobber $dst" in {
def ATOMIC_CMP_SWAP32 : C33Pseudo<(outs GPR:$dst),
                                  (ins GPR:$ptr, GPR:$cmp, GPR:$new),
    [(set GPR:$dst, (atomic_cmp_swap_i32 GPR:$ptr, GPR:$cmp, GPR:$new))]>;
def ATOMIC_SWAP32 : C33Pseudo<(outs GPR:$dst), (ins GPR:$ptr, GPR:$new),
    [(set GPR:$dst, (atomic_swap_i32 GPR:$ptr, GPR:$new))]>;
}
// Two words.
let Constraints = "@earlyclobber $lo,@earlyclobber $hi" in {
def ATOMIC_LOAD64 : C33Pseudo<(outs GPR:$lo, GPR:$hi), (ins GPR:$ptr)>;
def ATOMIC_SWAP64 : C33Pseudo<(outs GPR:$lo, GPR:$hi),
                              (ins GPR:$ptr, GPR:$newlo, GPR:$newhi)>;
def ATOMIC_CMP_SWAP64
    : C33Pseudo<(outs GPR:$lo, GPR:$hi),
                (ins GPR:$ptr, GPR:$cmplo, GPR:$cmphi, GPR:$newlo,
                     GPR:$newhi)>;
}
}

// The extended core: loops of ll.w and sc.w, or of ll.d and sc.d.
let Defs = [PSR], hasSideEffects = 1, mayLoad = 1, mayStore = 1,
    Constraints = "@earlyclobber $dst", Predicates = [HasMMU] in {
def LLSC_CMP_SWAP32 : C33Pseudo<(outs GPR:$dst),
                                (ins GPR:$ptr, GPR:$cmp, GPR:$new),
    [(set GPR:$dst, (atomic_cmp_swap_i32 GPR:$ptr, GPR:$cmp, GPR:$new))]>;
def LLSC_SWAP32 : C33Pseudo<(outs GPR:$dst), (ins GPR:$ptr, GPR:$new),
    [(set GPR:$dst, (atomic_swap_i32 GPR:$ptr, GPR:$new))]>;
def LLSC_CMP_SWAP64
    : C33Pseudo<(outs DPR:$dst),
                (ins GPR:$ptr, GPR:$cmplo, GPR:$cmphi, DPR:$new)>;
def LLSC_SWAP64 : C33Pseudo<(outs DPR:$dst), (ins GPR:$ptr, DPR:$new)>;
}

//===----------------------------------------------------------------------===//
// Patterns
//===----------------------------------------------------------------------===//

// Small constants without ext.
def : Pat<(i32 simm6:$imm), (LDI simm6:$imm)>;

// add and sub of a small negative constant swap.
def : Pat<(add GPR:$src, uimm6neg:$imm), (SUBri GPR:$src, (NegImm $imm))>;
def : Pat<(sub GPR:$src, uimm6neg:$imm), (ADDri GPR:$src, (NegImm $imm))>;

// Symbols.
def : Pat<(C33wrapper tglobaladdr:$a), (LA tglobaladdr:$a)>;
def : Pat<(C33wrapper texternalsym:$a), (LA texternalsym:$a)>;
def : Pat<(C33wrapper tblockaddress:$a), (LA tblockaddress:$a)>;
def : Pat<(C33wrapper tjumptable:$a), (LA tjumptable:$a)>;
def : Pat<(C33wrapper tconstpool:$a), (LA tconstpool:$a)>;

// FDPIC addresses.
def : Pat<(C33pool GPR:$dp, tglobaladdr:$a, timm:$k), (LDPOOL GPR:$dp, tglobaladdr:$a, timm:$k)>;
def : Pat<(C33pool GPR:$dp, tglobaltlsaddr:$a, timm:$k), (LDPOOL GPR:$dp, tglobaltlsaddr:$a, timm:$k)>;
def : Pat<(C33pool GPR:$dp, texternalsym:$a, timm:$k), (LDPOOL GPR:$dp, texternalsym:$a, timm:$k)>;
def : Pat<(C33pool GPR:$dp, tblockaddress:$a, timm:$k), (LDPOOL GPR:$dp, tblockaddress:$a, timm:$k)>;
def : Pat<(C33pool GPR:$dp, tconstpool:$a, timm:$k), (LDPOOL GPR:$dp, tconstpool:$a, timm:$k)>;
def : Pat<(C33dpaddr GPR:$dp, tglobaladdr:$a), (DPADD GPR:$dp, tglobaladdr:$a)>;
def : Pat<(C33pooladdr GPR:$dp, tglobaltlsaddr:$a, timm:$k),
          (POOLADD GPR:$dp, tglobaltlsaddr:$a, timm:$k)>;

// C33 Linux ELF addresses.
def : Pat<(C33dpfar GPR:$dp, tglobaladdr:$a), (DPFAR GPR:$dp, tglobaladdr:$a)>;
def : Pat<(C33dpfar GPR:$dp, texternalsym:$a), (DPFAR GPR:$dp, texternalsym:$a)>;
def : Pat<(C33dpfar GPR:$dp, tblockaddress:$a), (DPFAR GPR:$dp, tblockaddress:$a)>;
def : Pat<(C33dpfar GPR:$dp, tjumptable:$a), (DPFAR GPR:$dp, tjumptable:$a)>;
def : Pat<(C33dpfar GPR:$dp, tconstpool:$a), (DPFAR GPR:$dp, tconstpool:$a)>;

// Binary32 values are words in the general registers.
def FPImmLo : SDNodeXForm<fpimm, [{
  APInt Bits = N->getValueAPF().bitcastToAPInt();
  return CurDAG->getTargetConstant(Bits.trunc(32), SDLoc(N), MVT::i32);
}]>;
def FPImmHi : SDNodeXForm<fpimm, [{
  APInt Bits = N->getValueAPF().bitcastToAPInt();
  return CurDAG->getTargetConstant(Bits.lshr(32).trunc(32), SDLoc(N), MVT::i32);
}]>;
let Predicates = [HasMMU] in {
def : Pat<(f32 fpimm:$v), (COPY_TO_REGCLASS (LI (FPImmLo $v)), GPRF32)>;
// Binary64 constants that appear after legalization.
def : Pat<(f64 fpimm:$v), (REG_SEQUENCE DPR, (LI (FPImmLo $v)), sub_lo,
                                        (LI (FPImmHi $v)), sub_hi)>;
def : Pat<(f32 (bitconvert GPR:$a)), (COPY_TO_REGCLASS GPR:$a, GPRF32)>;
def : Pat<(i32 (bitconvert GPRF32:$a)), (COPY_TO_REGCLASS GPRF32:$a, GPR)>;
def : Pat<(f32 (load addr:$addr)), (COPY_TO_REGCLASS (LDW addr:$addr), GPRF32)>;
def : Pat<(store GPRF32:$rs, addr:$addr),
          (STW (COPY_TO_REGCLASS GPRF32:$rs, GPR), addr:$addr)>;
}

// Calls.
def : Pat<(C33call tglobaladdr:$dst), (CALLsym tglobaladdr:$dst)>;
def : Pat<(C33call texternalsym:$dst), (CALLsym texternalsym:$dst)>;
def : Pat<(C33tailcall tglobaladdr:$dst), (TAILJMP tglobaladdr:$dst)>;
def : Pat<(C33tailcall texternalsym:$dst), (TAILJMP texternalsym:$dst)>;
def : Pat<(C33tailcall GPR:$r), (TAILJMPr GPR:$r)>;

// 64-bit addition and subtraction: the carry (borrow) passes from the low
// word to adc (sbc) in the flags.  ld.w and ext leave the flags alone, so a
// constant can be loaded between the two.
def : Pat<(addc GPR:$src, GPR:$rs), (ADDrr GPR:$src, GPR:$rs)>;
def : Pat<(addc GPR:$src, uimm6:$imm), (ADDri GPR:$src, uimm6:$imm)>;
def : Pat<(addc GPR:$src, imm:$imm), (ADDrx GPR:$src, imm:$imm)>;
def : Pat<(adde GPR:$src, GPR:$rs), (ADCrr GPR:$src, GPR:$rs)>;
def : Pat<(adde GPR:$src, imm:$imm), (ADCrr GPR:$src, (LI imm:$imm))>;
def : Pat<(subc GPR:$src, GPR:$rs), (SUBrr GPR:$src, GPR:$rs)>;
def : Pat<(subc GPR:$src, uimm6:$imm), (SUBri GPR:$src, uimm6:$imm)>;
def : Pat<(subc GPR:$src, imm:$imm), (SUBrx GPR:$src, imm:$imm)>;
def : Pat<(sube GPR:$src, GPR:$rs), (SBCrr GPR:$src, GPR:$rs)>;
def : Pat<(sube GPR:$src, imm:$imm), (SBCrr GPR:$src, (LI imm:$imm))>;

// Atomic loads and stores of a word or less are single accesses.
def : Pat<(i32 (atomic_load_8 addr:$addr)), (LDUB addr:$addr)>;
def : Pat<(i32 (atomic_load_16 addr:$addr)), (LDUH addr:$addr)>;
def : Pat<(i32 (atomic_load_32 addr:$addr)), (LDW addr:$addr)>;
def : Pat<(atomic_store_8 GPR:$rs, addr:$addr), (STB GPR:$rs, addr:$addr)>;
def : Pat<(atomic_store_16 GPR:$rs, addr:$addr), (STH GPR:$rs, addr:$addr)>;
def : Pat<(atomic_store_32 GPR:$rs, addr:$addr), (STW GPR:$rs, addr:$addr)>;

// Loads whose extension does not matter.
def : Pat<(extloadi8 addr:$addr), (LDUB addr:$addr)>;
def : Pat<(extloadi16 addr:$addr), (LDUH addr:$addr)>;
