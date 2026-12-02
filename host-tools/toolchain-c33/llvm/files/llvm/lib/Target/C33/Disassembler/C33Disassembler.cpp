//===-- C33Disassembler.cpp - Disassemble C33 machine code ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Decodes one 16-bit word at a time; an ext word is an instruction of its
// own here, matching objdump's output.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/C33MCTargetDesc.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCDecoder.h"
#include "llvm/MC/MCDecoderOps.h"
#include "llvm/MC/MCDisassembler/MCDisassembler.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/MathExtras.h"

using namespace llvm;
using namespace llvm::MCD;

#define DEBUG_TYPE "c33-disassembler"

using DecodeStatus = MCDisassembler::DecodeStatus;

namespace {
class C33Disassembler : public MCDisassembler {
public:
  C33Disassembler(const MCSubtargetInfo &STI, MCContext &Ctx)
      : MCDisassembler(STI, Ctx) {}

  DecodeStatus getInstruction(MCInst &Instr, uint64_t &Size,
                              ArrayRef<uint8_t> Bytes, uint64_t Address,
                              raw_ostream &CStream) const override;
};
} // namespace

static const MCPhysReg GPRDecoderTable[] = {
    C33::R0,  C33::R1,  C33::R2,  C33::R3,  C33::R4,  C33::R5,
    C33::R6,  C33::R7,  C33::R8,  C33::R9,  C33::R10, C33::R11,
    C33::R12, C33::R13, C33::R14, C33::R15};

static const MCPhysReg SPRDecoderTable[] = {
    C33::PSR,  C33::SP,   C33::ALR,  C33::AHR,  C33::LCO,
    C33::LSA,  C33::LEA,  C33::SOR,  C33::TTBR, C33::DP,
    C33::IDIR, C33::DBBR, 0,         C33::USP,  C33::SSP,
    C33::PC};

static DecodeStatus DecodeGPRRegisterClass(MCInst &Inst, unsigned RegNo,
                                           uint64_t Address,
                                           const MCDisassembler *Decoder) {
  if (RegNo > 15)
    return MCDisassembler::Fail;
  Inst.addOperand(MCOperand::createReg(GPRDecoderTable[RegNo]));
  return MCDisassembler::Success;
}

static DecodeStatus DecodeSPRRegisterClass(MCInst &Inst, unsigned RegNo,
                                           uint64_t Address,
                                           const MCDisassembler *Decoder) {
  if (RegNo > 15 || !SPRDecoderTable[RegNo])
    return MCDisassembler::Fail;
  Inst.addOperand(MCOperand::createReg(SPRDecoderTable[RegNo]));
  return MCDisassembler::Success;
}

static DecodeStatus DecodeSPRWRegisterClass(MCInst &Inst, unsigned RegNo,
                                            uint64_t Address,
                                            const MCDisassembler *Decoder) {
  if (RegNo == 10 || RegNo == 11)
    return MCDisassembler::Fail;
  return DecodeSPRRegisterClass(Inst, RegNo, Address, Decoder);
}

// The %sp of [%sp+imm6] and add/sub %sp,imm10: implied by the opcode.
static DecodeStatus DecodeSPRegClassRegisterClass(MCInst &Inst,
                                                  const MCDisassembler *) {
  Inst.addOperand(MCOperand::createReg(C33::SP));
  return MCDisassembler::Success;
}

template <unsigned Bits>
static DecodeStatus decodeUImm(MCInst &Inst, uint64_t Imm, uint64_t Address,
                               const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm(Imm & maskTrailingOnes<uint64_t>(Bits)));
  return MCDisassembler::Success;
}

static DecodeStatus decodeUImm6(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  return decodeUImm<6>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm4(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  return decodeUImm<4>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm3(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  return decodeUImm<3>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm2(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  return decodeUImm<2>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm5(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  return decodeUImm<5>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm10(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                 const MCDisassembler *Decoder) {
  return decodeUImm<10>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm13(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                 const MCDisassembler *Decoder) {
  return decodeUImm<13>(Inst, Imm, Address, Decoder);
}
static DecodeStatus decodeUImm5Hi(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                  const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm((Imm & 0xf) + 16));
  return MCDisassembler::Success;
}
static DecodeStatus decodeSImm6(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm(SignExtend64<6>(Imm)));
  return MCDisassembler::Success;
}
// A displacement in halfwords from the branch.
static DecodeStatus decodePCRel8(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                 const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm(SignExtend64<8>(Imm)));
  return MCDisassembler::Success;
}

#include "C33GenDisassemblerTables.inc"

DecodeStatus C33Disassembler::getInstruction(MCInst &Instr, uint64_t &Size,
                                             ArrayRef<uint8_t> Bytes,
                                             uint64_t Address,
                                             raw_ostream &CStream) const {
  if (Bytes.size() < 2) {
    Size = 0;
    return MCDisassembler::Fail;
  }
  Size = 2;
  uint16_t Insn = Bytes[0] | (Bytes[1] << 8);
  return decodeInstruction(DecoderTableC3316, Instr, Insn, Address, this, STI);
}

static MCDisassembler *createC33Disassembler(const Target &T,
                                             const MCSubtargetInfo &STI,
                                             MCContext &Ctx) {
  return new C33Disassembler(STI, Ctx);
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void
LLVMInitializeC33Disassembler() {
  TargetRegistry::RegisterMCDisassembler(getTheC33Target(),
                                         createC33Disassembler);
}
