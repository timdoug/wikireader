//===-- C33RegisterInfo.td - C33 register file -------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Sixteen general registers and the special registers that ld.w %sd,%rs and
// ld.w %rd,%ss name by number (S1C33 PE Core Manual, section 2).
//
//===----------------------------------------------------------------------===//

class C33Reg<bits<4> Enc, string n, list<string> alt = []> : Register<n> {
  let HWEncoding{3-0} = Enc;
  let Namespace = "C33";
  let AltNames = alt;
}

foreach I = 0-15 in
  def R#I : C33Reg<I, "r"#I>, DwarfRegNum<[I]>;

// The binary64 registers of the extended core: an even general register, with the
// low word, and the odd one after it. Assembly names the even one
// (C33InstPrinter.cpp, C33AsmParser.cpp).
let Namespace = "C33" in {
def sub_lo : SubRegIndex<32>;
def sub_hi : SubRegIndex<32, 32>;
}
foreach I = [0, 2, 4, 6, 8, 10, 12, 14] in
  def D#I : RegisterWithSubRegs<"d"#I, [!cast<Register>("R"#I),
                                        !cast<Register>("R"#!add(I, 1))]> {
    let HWEncoding{3-0} = I;
    let Namespace = "C33";
    let SubRegIndices = [sub_lo, sub_hi];
    let CoveredBySubRegs = 1;
  }

// The vector registers of the extended core (kv260/MMU.md 8.12).
foreach I = 0-15 in
  def V#I : C33Reg<I, "v"#I>;

// Special registers, numbered as the ld.w %sd/%ss field.
// DWARF numbers are GCC's: %sp, %alr, %ahr and the flags follow the general
// registers, and the return address is column 22 (gcc/ABI.md), given here to
// %pc.
def PSR  : C33Reg<0,  "psr">,  DwarfRegNum<[19]>;
def SP   : C33Reg<1,  "sp">,   DwarfRegNum<[16]>;
def ALR  : C33Reg<2,  "alr">,  DwarfRegNum<[17]>;
def AHR  : C33Reg<3,  "ahr">,  DwarfRegNum<[18]>;
def LCO  : C33Reg<4,  "lco">;
def LSA  : C33Reg<5,  "lsa">;
def LEA  : C33Reg<6,  "lea">;
def SOR  : C33Reg<7,  "sor">;
def TTBR : C33Reg<8,  "ttbr">;
def DP   : C33Reg<9,  "dp">;
def IDIR : C33Reg<10, "idir">;
def DBBR : C33Reg<11, "dbbr">;
def USP  : C33Reg<13, "usp">;
def SSP  : C33Reg<14, "ssp">;
def PC   : C33Reg<15, "pc">,   DwarfRegNum<[22]>;
// The same field as numbered on the extended core (kv260/MMU.md).
def PTBR  : C33Reg<4,  "ptbr">;
def FAR   : C33Reg<5,  "far">;
def FSR   : C33Reg<6,  "fsr">;
def MMUCR : C33Reg<7,  "mmucr">;
def TP    : C33Reg<9,  "tp">;
def CPUID : C33Reg<12, "cpuid">;

// Call-clobbered registers come first, so a leaf function's prologue stays
// empty; the callee-saved %r0-%r3 last, lowest first, so a save block is
// short.  %r15
// is the data area pointer and never allocated (C33RegisterInfo.cpp).
def GPR : RegisterClass<"C33", [i32], 32,
                        (add R4, R5, R6, R7, R8, R9, R10, R11, R12, R13, R14,
                             R0, R1, R2, R3, R15)>;

// Binary32 on the extended core, in the general registers. The common subclass
// of two classes is the first in name order among equal ones, which is GPR
// here, and the type lists below cover the subclasses of both.
def GPRF32 : RegisterClass<"C33", [f32], 32, (add GPR)>;

// Binary64 on the extended core. D14 is for the assembler: the high word
// is %r15.
def DPR : RegisterClass<"C33", [f64], 32,
                        (add D4, D6, D8, D10, D12, D0, D2, D14)>;

// Every vector register is caller-saved. The stack is aligned to a word, and the
// loads and stores have no alignment.
def VR : RegisterClass<"C33", [v16i8, v8i16, v4i32, v4f32], 32,
                       (add (sequence "V%u", 0, 15))> {
  let Size = 128;
}

// The registers that extended instructions encode for an operand.
class GPRPick<list<Register> regs>
    : RegisterClass<"C33", [i32, f32], 32, (add regs)>;
def GPR6or7   : GPRPick<[R6, R7]>;
def GPR8or9   : GPRPick<[R8, R9]>;
def GPR10or11 : GPRPick<[R10, R11]>;
def GPR12or14 : GPRPick<[R12, R14]>;
def GPR13or15 : GPRPick<[R13, R15]>;
def GPR14or15 : GPRPick<[R14, R15]>;
def GPROdd    : GPRPick<[R5, R7, R9, R11, R13, R1, R3, R15]>;

// A memory base: a general register, or %sp once a frame index has been
// replaced.
def GPRSP : RegisterClass<"C33", [i32], 32, (add GPR, SP)>;

// The special registers, for ld.w %sd,%rs and ld.w %rd,%ss.
def SPR : RegisterClass<"C33", [i32], 32,
                        (add PSR, SP, ALR, AHR, LCO, LSA, LEA, SOR, TTBR, DP,
                             IDIR, DBBR, USP, SSP, PC, PTBR, FAR, FSR, MMUCR,
                             TP, CPUID)> {
  let isAllocatable = 0;
}

// The special registers ld.w %sd,%rs can write: %idir and %dbbr are
// read-only.
def SPRW : RegisterClass<"C33", [i32], 32,
                         (add PSR, SP, ALR, AHR, LCO, LSA, LEA, SOR, TTBR, DP,
                              USP, SSP, PC, PTBR, FAR, FSR, MMUCR, TP)> {
  let isAllocatable = 0;
}

def SPRegClass : RegisterClass<"C33", [i32], 32, (add SP)> {
  let isAllocatable = 0;
}

def CCR : RegisterClass<"C33", [i32], 32, (add PSR)> {
  let CopyCost = -1;
  let isAllocatable = 0;
}

def MulAcc : RegisterClass<"C33", [i32], 32, (add ALR, AHR)> {
  let isAllocatable = 0;
}
