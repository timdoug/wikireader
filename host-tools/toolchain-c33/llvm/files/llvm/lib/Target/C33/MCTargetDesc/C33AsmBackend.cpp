//===-- C33AsmBackend.cpp - C33 assembler backend -------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Fixups are applied with the arithmetic of binutils' bfd/elf32-c33.c for
// the relocations they become.  A PC-relative displacement counts from the final word of a
// branch, jump or call, so the value of an rh fixup on its first ext word is
// less 4, and of an rm fixup on the word before the final one less 2.
//
// Branches, jumps and calls relax: the base form reaches 256 bytes, one ext
// word 2 MB, two ext words anywhere.  A target in another section or file
// takes two.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/C33BaseInfo.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/MC/MCAsmBackend.h"
#include "llvm/MC/MCAssembler.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCELFObjectWriter.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCObjectWriter.h"
#include "llvm/MC/MCSection.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/MCValue.h"
#include "llvm/Support/EndianStream.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

namespace {

class C33AsmBackend : public MCAsmBackend {
  Triple::OSType OSType;

public:
  C33AsmBackend(Triple::OSType OSType)
      : MCAsmBackend(endianness::little), OSType(OSType) {}

  std::unique_ptr<MCObjectTargetWriter>
  createObjectTargetWriter() const override {
    return createC33ELFObjectWriter(MCELFObjectTargetWriter::getOSABI(OSType));
  }

  std::optional<MCFixupKind> getFixupKind(StringRef Name) const override;
  MCFixupKindInfo getFixupKindInfo(MCFixupKind Kind) const override;

  void applyFixup(const MCFragment &F, const MCFixup &Fixup,
                  const MCValue &Target, uint8_t *Data, uint64_t Value,
                  bool IsResolved) override;

  bool mayNeedRelaxation(unsigned Opcode, ArrayRef<MCOperand> Operands,
                         const MCSubtargetInfo &STI) const override;
  bool fixupNeedsRelaxationAdvanced(const MCFragment &F, const MCFixup &Fixup,
                                    const MCValue &Target, uint64_t Value,
                                    bool Resolved) const override;
  void relaxInstruction(MCInst &Inst,
                        const MCSubtargetInfo &STI) const override;

  unsigned getMinimumNopSize() const override { return 2; }
  bool writeNopData(raw_ostream &OS, uint64_t Count,
                    const MCSubtargetInfo *STI) const override;
};

} // namespace

// The names for .reloc. The call graph section of a profile-guided build has
// BFD_RELOC_NONE entries.
std::optional<MCFixupKind> C33AsmBackend::getFixupKind(StringRef Name) const {
  unsigned Type = StringSwitch<unsigned>(Name)
#define ELF_RELOC(NAME, ID) .Case(#NAME, ID)
#include "llvm/BinaryFormat/ELFRelocs/C33.def"
#undef ELF_RELOC
                      .Case("BFD_RELOC_NONE", ELF::R_C33_NONE)
                      .Case("BFD_RELOC_16", ELF::R_C33_16)
                      .Case("BFD_RELOC_32", ELF::R_C33_32)
                      .Default(-1u);
  if (Type == -1u)
    return std::nullopt;
  return static_cast<MCFixupKind>(FirstLiteralRelocationKind + Type);
}

MCFixupKindInfo C33AsmBackend::getFixupKindInfo(MCFixupKind Kind) const {
  // The bit ranges are those of the field in the word; some fixups fill only
  // part of it.
  static const MCFixupKindInfo Infos[C33::NumTargetFixupKinds] = {
      {"fixup_c33_h", 0, 13, 0},  {"fixup_c33_m", 0, 13, 0},
      {"fixup_c33_ah", 0, 13, 0}, {"fixup_c33_al", 0, 13, 0},
      {"fixup_c33_dh", 0, 13, 0}, {"fixup_c33_dl", 0, 13, 0},
      {"fixup_c33_dph", 0, 13, 0}, {"fixup_c33_dpm", 0, 13, 0},
      {"fixup_c33_rh", 0, 13, 0}, {"fixup_c33_rm", 0, 13, 0},
      {"fixup_c33_rl", 0, 8, 0},  {"fixup_c33_l", 4, 6, 0},
      {"fixup_c33_dpl", 4, 6, 0},
  };
  // A relocation from .reloc is emitted without a change to the word.
  if (mc::isRelocation(Kind))
    return {};
  if (Kind < FirstTargetFixupKind)
    return MCAsmBackend::getFixupKindInfo(Kind);
  assert(unsigned(Kind - FirstTargetFixupKind) < C33::NumTargetFixupKinds &&
         "invalid fixup kind");
  return Infos[Kind - FirstTargetFixupKind];
}

// The bits a fixup adds to its word.
static uint32_t fixupBits(unsigned Kind, uint32_t V) {
  switch (Kind) {
  case C33::fixup_c33_h:
    return (V >> 19) & 0x1fff;
  case C33::fixup_c33_m:
    return (V >> 6) & 0x1fff;
  case C33::fixup_c33_l:
    return (V & 0x3f) << 4;
  case C33::fixup_c33_ah:
  case C33::fixup_c33_dh:
    return (V >> 13) & 0x1fff;
  case C33::fixup_c33_al:
  case C33::fixup_c33_dl:
    return V & 0x1fff;
  case C33::fixup_c33_rh:
    return ((V - 4) >> 19) & 0x1ff8;
  case C33::fixup_c33_rm:
    return ((V - 2) >> 9) & 0x1fff;
  case C33::fixup_c33_rl:
    return (V >> 1) & 0xff;
  default:
    llvm_unreachable("unknown fixup kind");
  }
}

void C33AsmBackend::applyFixup(const MCFragment &F, const MCFixup &Fixup,
                               const MCValue &Target, uint8_t *Data,
                               uint64_t Value, bool IsResolved) {
  if (C33::isDataSpecifier(Target.getSpecifier()))
    IsResolved = false;
  maybeAddReloc(F, Fixup, Target, Value, IsResolved);
  if (!IsResolved || mc::isRelocation(Fixup.getKind()))
    return;

  unsigned Kind = Fixup.getKind();
  switch (Kind) {
  case FK_Data_1:
    Data[0] = Value;
    return;
  case FK_Data_2:
    support::endian::write<uint16_t>(Data, Value, endianness::little);
    return;
  case FK_Data_4:
    support::endian::write<uint32_t>(Data, Value, endianness::little);
    return;
  case FK_Data_8:
    support::endian::write<uint64_t>(Data, Value, endianness::little);
    return;
  default:
    break;
  }

  MCContext &Ctx = getContext();
  int64_t SV = static_cast<int64_t>(Value);
  if (Kind == C33::fixup_c33_rl && (SV & 1))
    Ctx.reportError(Fixup.getLoc(), "branch target is not halfword aligned");
  if (Kind == C33::fixup_c33_dh || Kind == C33::fixup_c33_dl)
    Ctx.reportError(Fixup.getLoc(),
                    "doff_hi/doff_lo are relative to __dp, which the linker resolves");
  if (Kind == C33::fixup_c33_dph || Kind == C33::fixup_c33_dpm ||
      Kind == C33::fixup_c33_dpl) {
    Ctx.reportError(Fixup.getLoc(), "dpoff_h, dpoff_m and dpoff_l are relative "
                                    "to __dp, which the linker resolves");
    return;
  }

  uint16_t Word = support::endian::read<uint16_t>(Data, endianness::little);
  Word |= fixupBits(Kind, static_cast<uint32_t>(Value));
  support::endian::write<uint16_t>(Data, Word, endianness::little);
}

bool C33AsmBackend::mayNeedRelaxation(unsigned Opcode,
                                      ArrayRef<MCOperand> Operands,
                                      const MCSubtargetInfo &STI) const {
  return C33::getRelaxedOpcode(Opcode) && !Operands.empty() &&
         Operands[0].isExpr();
}

bool C33AsmBackend::fixupNeedsRelaxationAdvanced(const MCFragment &F,
                                                 const MCFixup &Fixup,
                                                 const MCValue &Target,
                                                 uint64_t Value,
                                                 bool Resolved) const {
  // The instruction the fixup belongs to: a fixup's offset counts from the
  // start of its fragment, which may hold other instructions before it.
  unsigned Opcode =
      F.getKind() == MCFragment::FT_Relaxable ? F.getOpcode() : 0;
  bool Long = C33::getLongFormExtWords(Opcode) != 0;
  if (!Resolved) {
    // A target the linker places: one ext word without long calls, two
    // with them.
    const MCSubtargetInfo *STI = F.getSubtargetInfo();
    return !(Long && STI && !STI->hasFeature(C33::FeatureLongCalls));
  }
  int64_t D = static_cast<int64_t>(Value);
  switch (unsigned(Fixup.getKind())) {
  case C33::fixup_c33_rl:
    // The final word.  Alone it reaches -256..254; after an ext word, whose
    // fixup sees the same target, 22 bits.
    return Long ? !isInt<22>(D) : !isInt<9>(D);
  case C33::fixup_c33_rm:
    return !isInt<22>(D - 2);
  default:
    return false;
  }
}

void C33AsmBackend::relaxInstruction(MCInst &Inst,
                                     const MCSubtargetInfo &STI) const {
  unsigned Relaxed = C33::getRelaxedOpcode(Inst.getOpcode());
  assert(Relaxed && "instruction does not relax");
  Inst.setOpcode(Relaxed);
}

bool C33AsmBackend::writeNopData(raw_ostream &OS, uint64_t Count,
                                 const MCSubtargetInfo *STI) const {
  if (Count % 2)
    OS.write('\0');
  // nop is 0x0000.
  OS.write_zeros(Count - Count % 2);
  return true;
}

MCAsmBackend *llvm::createC33AsmBackend(const Target &T,
                                        const MCSubtargetInfo &STI,
                                        const MCRegisterInfo &MRI,
                                        const MCTargetOptions &Options) {
  return new C33AsmBackend(STI.getTargetTriple().getOS());
}
