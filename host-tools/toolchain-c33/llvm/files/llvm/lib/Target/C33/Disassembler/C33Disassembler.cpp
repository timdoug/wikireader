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

static const MCPhysReg MMUSPRDecoderTable[] = {
    C33::PSR,  C33::SP,   C33::ALR,   C33::AHR, C33::PTBR,
    C33::FAR,  C33::FSR,  C33::MMUCR, C33::TTBR, C33::TP,
    C33::IDIR, C33::DBBR, C33::CPUID, C33::USP, C33::SSP,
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
  const MCPhysReg *Table =
      Decoder->getSubtargetInfo().hasFeature(C33::FeatureMMU)
          ? MMUSPRDecoderTable
          : SPRDecoderTable;
  if (RegNo > 15 || !Table[RegNo])
    return MCDisassembler::Fail;
  Inst.addOperand(MCOperand::createReg(Table[RegNo]));
  return MCDisassembler::Success;
}

static DecodeStatus DecodeSPRWRegisterClass(MCInst &Inst, unsigned RegNo,
                                            uint64_t Address,
                                            const MCDisassembler *Decoder) {
  if (RegNo >= 10 && RegNo <= 12)
    return MCDisassembler::Fail;
  return DecodeSPRRegisterClass(Inst, RegNo, Address, Decoder);
}

// Operands of the extended core whose fields hold only the bits that vary.
template <unsigned Fixed>
static DecodeStatus decodePick(MCInst &Inst, unsigned RegNo, uint64_t Address,
                               const MCDisassembler *Decoder) {
  return DecodeGPRRegisterClass(Inst, RegNo | Fixed, Address, Decoder);
}
static constexpr auto DecodeGPR6or7RegisterClass = decodePick<6>;
static constexpr auto DecodeGPR8or9RegisterClass = decodePick<8>;
static constexpr auto DecodeGPR10or11RegisterClass = decodePick<10>;
static constexpr auto DecodeGPR12or14RegisterClass = decodePick<12>;
static constexpr auto DecodeGPR13or15RegisterClass = decodePick<13>;
static constexpr auto DecodeGPR14or15RegisterClass = decodePick<14>;
static constexpr auto DecodeGPROddRegisterClass = decodePick<1>;
static constexpr auto DecodeGPRF32RegisterClass = decodePick<0>;

static DecodeStatus DecodeDPRRegisterClass(MCInst &Inst, unsigned RegNo,
                                           uint64_t Address,
                                           const MCDisassembler *Decoder) {
  static const MCPhysReg Table[] = {C33::D0, C33::D2,  C33::D4,  C33::D6,
                                    C33::D8, C33::D10, C33::D12, C33::D14};
  if (RegNo > 15 || RegNo % 2)
    return MCDisassembler::Fail;
  Inst.addOperand(MCOperand::createReg(Table[RegNo / 2]));
  return MCDisassembler::Success;
}

static DecodeStatus DecodeVRRegisterClass(MCInst &Inst, unsigned RegNo,
                                          uint64_t Address,
                                          const MCDisassembler *Decoder) {
  if (RegNo > 15)
    return MCDisassembler::Fail;
  Inst.addOperand(MCOperand::createReg(C33::V0 + RegNo));
  return MCDisassembler::Success;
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
static DecodeStatus decodeSImm12(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                 const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm(SignExtend64<12>(Imm)));
  return MCDisassembler::Success;
}
static DecodeStatus decodeSImm13(MCInst &Inst, uint64_t Imm, uint64_t Address,
                                 const MCDisassembler *Decoder) {
  Inst.addOperand(MCOperand::createImm(SignExtend64<13>(Imm)));
  return MCDisassembler::Success;
}
// A vector load or store that adds to the base: the base is an operand twice.
template <bool Load>
static DecodeStatus decodeVecPostInc(MCInst &Inst, uint32_t Insn,
                                     uint64_t Address,
                                     const MCDisassembler *Decoder) {
  MCOperand Data = MCOperand::createReg(C33::V0 + ((Insn >> 16) & 15));
  MCOperand Base = MCOperand::createReg(GPRDecoderTable[(Insn >> 20) & 15]);
  if (Load)
    Inst.addOperand(Data);
  Inst.addOperand(Base);
  if (!Load)
    Inst.addOperand(Data);
  Inst.addOperand(Base);
  Inst.addOperand(MCOperand::createImm(SignExtend64<12>(Insn)));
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
  // A vector instruction: an ext word and a halfword from 0xf000.
  if (STI.hasFeature(C33::FeatureVector) && Bytes.size() >= 4 &&
      (Insn & 0xe000) == 0xc000 && (Bytes[3] & 0xf0) == 0xf0) {
    uint32_t Pair = Insn | uint32_t(Bytes[2]) << 16 | uint32_t(Bytes[3]) << 24;
    if (decodeInstruction(DecoderTableC33V32, Instr, Pair, Address, this,
                          STI) != MCDisassembler::Fail) {
      Size = 4;
      return MCDisassembler::Success;
    }
    Instr.clear();
  }
  if (STI.hasFeature(C33::FeatureMMU)) {
    DecodeStatus S =
        decodeInstruction(DecoderTableC33MMU16, Instr, Insn, Address, this, STI);
    if (S != MCDisassembler::Fail)
      return S;
    Instr.clear();
  }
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
