//===-- C33InstPrinter.cpp - Print C33 MCInsts as gas assembly ------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The output is EPSON gas syntax: registers with %, immediates as the raw
// field (an [%sp+imm6] offset counts units of the access size), symbols with
// gas's relocation operators.
//
//===----------------------------------------------------------------------===//

#include "C33InstPrinter.h"
#include "C33MCTargetDesc.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "asm-printer"

#include "C33GenAsmWriter.inc"

void C33InstPrinter::printRegName(raw_ostream &O, MCRegister Reg) {
  // A binary64 pair prints as the register with the low word.
  if (Reg >= C33::D0 && Reg <= C33::D14)
    Reg = MRI.getSubReg(Reg, C33::sub_lo);
  O << '%' << getRegisterName(Reg);
}

void C33InstPrinter::printInst(const MCInst *MI, uint64_t Address,
                               StringRef Annot, const MCSubtargetInfo &STI,
                               raw_ostream &O) {
  printInstruction(MI, Address, O);
  printAnnotation(O, Annot);
}

void C33InstPrinter::printOperand(const MCInst *MI, unsigned OpNo,
                                  raw_ostream &O) {
  const MCOperand &Op = MI->getOperand(OpNo);
  if (Op.isReg()) {
    printRegName(O, Op.getReg());
    return;
  }
  if (Op.isImm()) {
    O << Op.getImm();
    return;
  }
  assert(Op.isExpr() && "unknown operand kind");
  MAI.printExpr(O, *Op.getExpr());
}

// A PC-relative target: a label, or with an address known (llvm-objdump)
// the address it reaches.
void C33InstPrinter::printOperand(const MCInst *MI, uint64_t Address,
                                  unsigned OpNo, raw_ostream &O) {
  const MCOperand &Op = MI->getOperand(OpNo);
  if (Op.isImm() && PrintBranchImmAsAddress) {
    O << formatHex(Address + Op.getImm() * 2);
    return;
  }
  printOperand(MI, OpNo, O);
}

void C33InstPrinter::printImm(const MCInst *MI, unsigned OpNo,
                              raw_ostream &O) {
  printOperand(MI, OpNo, O);
}

// The code generator's [base + offset] before expansion; only debug output
// prints it.
void C33InstPrinter::printMemOperand(const MCInst *MI, unsigned OpNo,
                                     raw_ostream &O) {
  O << '[';
  printOperand(MI, OpNo, O);
  O << '+';
  printOperand(MI, OpNo + 1, O);
  O << ']';
}
