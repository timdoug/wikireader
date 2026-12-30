//===-- C33MCCodeEmitter.cpp - Convert C33 code to machine code -----------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Every instruction is one little-endian 16-bit word, except the long forms
// of branches, jumps and calls, which are their final word after one or two
// ext words.  The displacement is laid out over the words in gas's split:
// two ext words hold bits 31:22 (in imm13 bits 12:3) and 21:9, one ext word
// bits 21:9, and the final word bits 8:1.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/C33BaseInfo.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/MC/MCCodeEmitter.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCFixup.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/EndianStream.h"

using namespace llvm;

#define DEBUG_TYPE "mccodeemitter"

STATISTIC(MCNumEmitted, "Number of MC instructions emitted");

namespace {

class C33MCCodeEmitter : public MCCodeEmitter {
  const MCInstrInfo &MCII;
  MCContext &Ctx;

public:
  C33MCCodeEmitter(const MCInstrInfo &MCII, MCContext &Ctx)
      : MCII(MCII), Ctx(Ctx) {}

  void encodeInstruction(const MCInst &MI, SmallVectorImpl<char> &CB,
                         SmallVectorImpl<MCFixup> &Fixups,
                         const MCSubtargetInfo &STI) const override;

  // TableGen'erated.
  uint64_t getBinaryCodeForInstr(const MCInst &MI,
                                 SmallVectorImpl<MCFixup> &Fixups,
                                 const MCSubtargetInfo &STI) const;

  unsigned getMachineOpValue(const MCInst &MI, const MCOperand &MO,
                             SmallVectorImpl<MCFixup> &Fixups,
                             const MCSubtargetInfo &STI) const;

  unsigned getImmOpValue(const MCInst &MI, unsigned OpNo,
                         SmallVectorImpl<MCFixup> &Fixups,
                         const MCSubtargetInfo &STI) const;
  unsigned getShiftHiOpValue(const MCInst &MI, unsigned OpNo,
                             SmallVectorImpl<MCFixup> &Fixups,
                             const MCSubtargetInfo &STI) const;
  unsigned getExtOpValue(const MCInst &MI, unsigned OpNo,
                         SmallVectorImpl<MCFixup> &Fixups,
                         const MCSubtargetInfo &STI) const;
  unsigned getLdImmOpValue(const MCInst &MI, unsigned OpNo,
                           SmallVectorImpl<MCFixup> &Fixups,
                           const MCSubtargetInfo &STI) const;
  unsigned getAddImmOpValue(const MCInst &MI, unsigned OpNo,
                            SmallVectorImpl<MCFixup> &Fixups,
                            const MCSubtargetInfo &STI) const;
  unsigned getPCRelOpValue(const MCInst &MI, unsigned OpNo,
                           SmallVectorImpl<MCFixup> &Fixups,
                           const MCSubtargetInfo &STI) const;
};

} // namespace

static void addFixup(SmallVectorImpl<MCFixup> &Fixups, uint32_t Offset,
                     const MCExpr *Value, unsigned Kind, bool PCRel = false) {
  Fixups.push_back(MCFixup::create(Offset, Value, MCFixupKind(Kind), PCRel));
}

// A relocation operator's expression and its specifier.
static std::pair<const MCExpr *, uint16_t> splitSpecifier(const MCExpr *E) {
  if (auto *S = dyn_cast<MCSpecifierExpr>(E))
    return {S->getSubExpr(), S->getSpecifier()};
  return {E, C33::S_None};
}

void C33MCCodeEmitter::encodeInstruction(const MCInst &MI,
                                         SmallVectorImpl<char> &CB,
                                         SmallVectorImpl<MCFixup> &Fixups,
                                         const MCSubtargetInfo &STI) const {
  unsigned Exts = C33::getLongFormExtWords(MI.getOpcode());
  if (Exts) {
    const MCOperand &MO = MI.getOperand(0);
    uint32_t Words[3];
    uint32_t Final = getBinaryCodeForInstr(MI, Fixups, STI);
    if (MO.isExpr()) {
      const MCExpr *E = MO.getExpr();
      if (Exts == 2) {
        addFixup(Fixups, 0, E, C33::fixup_c33_rh, true);
        addFixup(Fixups, 2, E, C33::fixup_c33_rm, true);
        addFixup(Fixups, 4, E, C33::fixup_c33_rl, true);
        Words[0] = Words[1] = 0xc000;
      } else {
        addFixup(Fixups, 0, E, C33::fixup_c33_rm, true);
        addFixup(Fixups, 2, E, C33::fixup_c33_rl, true);
        Words[0] = 0xc000;
      }
    } else {
      // A displacement in halfwords from the final word.
      uint32_t D = uint32_t(MO.getImm()) << 1;
      Final |= (D >> 1) & 0xff;
      if (Exts == 2) {
        Words[0] = C33::extWord(((D >> 22) & 0x3ff) << 3);
        Words[1] = C33::extWord(D >> 9);
      } else {
        Words[0] = C33::extWord(D >> 9);
      }
    }
    for (unsigned I = 0; I != Exts; ++I)
      support::endian::write<uint16_t>(CB, Words[I], endianness::little);
    support::endian::write<uint16_t>(CB, Final, endianness::little);
    ++MCNumEmitted;
    return;
  }

  uint64_t Bits = getBinaryCodeForInstr(MI, Fixups, STI);
  support::endian::write<uint16_t>(CB, Bits, endianness::little);
  // A vector instruction is an ext word and the final one.
  if (MCII.get(MI.getOpcode()).getSize() == 4)
    support::endian::write<uint16_t>(CB, Bits >> 16, endianness::little);
  ++MCNumEmitted;
}

unsigned C33MCCodeEmitter::getMachineOpValue(const MCInst &MI,
                                             const MCOperand &MO,
                                             SmallVectorImpl<MCFixup> &Fixups,
                                             const MCSubtargetInfo &STI) const {
  if (MO.isReg())
    return Ctx.getRegisterInfo()->getEncodingValue(MO.getReg());
  if (MO.isImm())
    return static_cast<unsigned>(MO.getImm());
  llvm_unreachable("unexpected symbolic operand");
}

unsigned C33MCCodeEmitter::getImmOpValue(const MCInst &MI, unsigned OpNo,
                                         SmallVectorImpl<MCFixup> &Fixups,
                                         const MCSubtargetInfo &STI) const {
  return static_cast<unsigned>(MI.getOperand(OpNo).getImm());
}

unsigned C33MCCodeEmitter::getShiftHiOpValue(const MCInst &MI, unsigned OpNo,
                                             SmallVectorImpl<MCFixup> &Fixups,
                                             const MCSubtargetInfo &STI) const {
  return static_cast<unsigned>(MI.getOperand(OpNo).getImm() - 16);
}

// ext imm13: a number, or a symbol with @h, @m, @ah, @al, @rh, @rm, doff_hi
// or doff_lo.
unsigned C33MCCodeEmitter::getExtOpValue(const MCInst &MI, unsigned OpNo,
                                         SmallVectorImpl<MCFixup> &Fixups,
                                         const MCSubtargetInfo &STI) const {
  const MCOperand &MO = MI.getOperand(OpNo);
  if (MO.isImm())
    return static_cast<unsigned>(MO.getImm()) & 0x1fff;
  auto [E, S] = splitSpecifier(MO.getExpr());
  switch (S) {
  case C33::S_H:
    addFixup(Fixups, 0, E, C33::fixup_c33_h);
    break;
  case C33::S_M:
    addFixup(Fixups, 0, E, C33::fixup_c33_m);
    break;
  case C33::S_AH:
    addFixup(Fixups, 0, E, C33::fixup_c33_ah);
    break;
  case C33::S_AL:
    addFixup(Fixups, 0, E, C33::fixup_c33_al);
    break;
  case C33::S_RH:
    addFixup(Fixups, 0, E, C33::fixup_c33_rh, true);
    break;
  case C33::S_RM:
    addFixup(Fixups, 0, E, C33::fixup_c33_rm, true);
    break;
  case C33::S_DOFF_HI:
    addFixup(Fixups, 0, E, C33::fixup_c33_dh);
    break;
  case C33::S_DOFF_LO:
    addFixup(Fixups, 0, E, C33::fixup_c33_dl);
    break;
  case C33::S_DPOFF_H:
    addFixup(Fixups, 0, E, C33::fixup_c33_dph);
    break;
  case C33::S_DPOFF_M:
    addFixup(Fixups, 0, E, C33::fixup_c33_dpm);
    break;
  default:
    // A plain expression: its low 13 bits.
    addFixup(Fixups, 0, E, C33::fixup_c33_al);
    break;
  }
  return 0;
}

// The sign6 of ld.w %rd,sign6, or the @l of a symbol.
unsigned C33MCCodeEmitter::getLdImmOpValue(const MCInst &MI, unsigned OpNo,
                                           SmallVectorImpl<MCFixup> &Fixups,
                                           const MCSubtargetInfo &STI) const {
  const MCOperand &MO = MI.getOperand(OpNo);
  if (MO.isImm())
    return static_cast<unsigned>(MO.getImm()) & 0x3f;
  auto [E, S] = splitSpecifier(MO.getExpr());
  (void)S;
  addFixup(Fixups, 0, E, C33::fixup_c33_l);
  return 0;
}

// The imm6 of add or sub, or dpoff_l(sym).
unsigned C33MCCodeEmitter::getAddImmOpValue(const MCInst &MI, unsigned OpNo,
                                            SmallVectorImpl<MCFixup> &Fixups,
                                            const MCSubtargetInfo &STI) const {
  const MCOperand &MO = MI.getOperand(OpNo);
  if (MO.isImm())
    return static_cast<unsigned>(MO.getImm()) & 0x3f;
  addFixup(Fixups, 0, splitSpecifier(MO.getExpr()).first, C33::fixup_c33_dpl);
  return 0;
}

// A branch, jump or call target: sign8 halfwords from the branch.  Long forms
// make their own fixups in encodeInstruction.
unsigned C33MCCodeEmitter::getPCRelOpValue(const MCInst &MI, unsigned OpNo,
                                           SmallVectorImpl<MCFixup> &Fixups,
                                           const MCSubtargetInfo &STI) const {
  const MCOperand &MO = MI.getOperand(OpNo);
  if (MO.isImm())
    return static_cast<unsigned>(MO.getImm()) & 0xff;
  if (C33::getLongFormExtWords(MI.getOpcode()))
    return 0;
  auto [E, S] = splitSpecifier(MO.getExpr());
  (void)S;
  addFixup(Fixups, 0, E, C33::fixup_c33_rl, true);
  return 0;
}

#include "C33GenMCCodeEmitter.inc"

MCCodeEmitter *llvm::createC33MCCodeEmitter(const MCInstrInfo &MCII,
                                            MCContext &Ctx) {
  return new C33MCCodeEmitter(MCII, Ctx);
}
