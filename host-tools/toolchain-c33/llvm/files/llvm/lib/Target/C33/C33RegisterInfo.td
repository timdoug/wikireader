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

// Integer pairs belong to ll.d, sc.d and 64-bit inline assembly. The
// assembler names the even GPR holding the low word.
let Namespace = "C33" in {
def sub_lo : SubRegIndex<32>;
def sub_hi : SubRegIndex<32, 32>;
def sub_s : SubRegIndex<32>;
def sub_d : SubRegIndex<64>;
}
foreach I = [0, 2, 4, 6, 8, 10, 12, 14] in
  def P#I : RegisterWithSubRegs<"p"#I, [!cast<Register>("R"#I),
                                        !cast<Register>("R"#!add(I, 1))]> {
    let HWEncoding{3-0} = I;
    let Namespace = "C33";
    let SubRegIndices = [sub_lo, sub_hi];
    let CoveredBySubRegs = 1;
  }

// The scalar views alias the corresponding SIMD register. A scalar
// definition clobbers the enclosing register by clearing its upper bits.
foreach I = 0-15 in {
  def S#I : C33Reg<I, "s"#I>, DwarfRegNum<[!add(I, 32)]>;
  def D#I : C33Reg<I, "d"#I>, DwarfRegAlias<!cast<Register>("S"#I)> {
    let SubRegs = [!cast<Register>("S"#I)];
    let SubRegIndices = [sub_s];
  }
  def V#I : C33Reg<I, "v"#I>, DwarfRegAlias<!cast<Register>("S"#I)> {
    let SubRegs = [!cast<Register>("D"#I)];
    let SubRegIndices = [sub_d];
  }
}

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

// P14 is assembler-only because it includes the data pointer.
def GPRPair : RegisterClass<"C33", [untyped], 32,
                           (add P4, P6, P8, P10, P12, P0, P2, P14)> {
  let Size = 64;
}

// Allocate the volatile registers first in every view. The four
// preserved registers are saved at their full width on first use.
class C33FPRegs<string Prefix, list<ValueType> Types>
    : RegisterClass<"C33", Types, 32,
                    (add (sequence Prefix#"%u", 0, 7),
                         (sequence Prefix#"%u", 12, 15),
                         (sequence Prefix#"%u", 8, 11))>;
def FPR : C33FPRegs<"S", [f32]>;
def DPR : C33FPRegs<"D", [f64]>;
def VR : C33FPRegs<"V", [v16i8, v8i16, v4i32, v4f32]> {
  let Size = 128;
}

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
