//===-- C33ELFObjectWriter.cpp - C33 ELF writer ---------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/C33BaseInfo.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCELFObjectWriter.h"
#include "llvm/MC/MCFixup.h"
#include "llvm/MC/MCObjectWriter.h"
#include "llvm/MC/MCSymbolELF.h"
#include "llvm/MC/MCValue.h"

using namespace llvm;

namespace {

class C33ELFObjectWriter : public MCELFObjectTargetWriter {
public:
  explicit C33ELFObjectWriter(uint8_t OSABI)
      : MCELFObjectTargetWriter(/*Is64Bit=*/false, OSABI, ELF::EM_SE_C33,
                                /*HasRelocationAddend=*/true) {}

protected:
  unsigned getRelocType(const MCFixup &Fixup, const MCValue &Target,
                        bool IsPCRel) const override;
  // A function descriptor belongs to the function, not to its section.
  bool needsRelocateWithSymbol(const MCValue &, unsigned Type) const override {
    return Type == ELF::R_C33_FUNCDESC;
  }
};

} // namespace

unsigned C33ELFObjectWriter::getRelocType(const MCFixup &Fixup,
                                          const MCValue &Target,
                                          bool IsPCRel) const {
  unsigned Kind = Fixup.getKind();
  if (mc::isRelocation(Kind))
    return Kind;
  switch (Kind) {
  case FK_NONE:
    return ELF::R_C33_NONE;
  case FK_Data_1:
    return ELF::R_C33_8;
  case FK_Data_2:
    return ELF::R_C33_16;
  case FK_Data_4:
    switch (Target.getSpecifier()) {
    case C33::S_DPREL:
      return ELF::R_C33_DPREL32;
    case C33::S_FUNCDESC:
      return ELF::R_C33_FUNCDESC;
    case C33::S_TLSLE:
    case C33::S_TLSIE:
    case C33::S_TLSMOD:
    case C33::S_TLSOFF:
      if (const MCSymbol *S = Target.getAddSym())
        static_cast<MCSymbolELF *>(const_cast<MCSymbol *>(S))
            ->setType(ELF::STT_TLS);
      return Target.getSpecifier() == C33::S_TLSLE    ? ELF::R_C33_TLS_LE32
             : Target.getSpecifier() == C33::S_TLSIE  ? ELF::R_C33_TLS_TPREL32
             : Target.getSpecifier() == C33::S_TLSMOD ? ELF::R_C33_TLS_DTPMOD32
                                                      : ELF::R_C33_TLS_DTPREL32;
    default:
      return IsPCRel ? ELF::R_C33_REL32 : ELF::R_C33_32;
    }
  case C33::fixup_c33_h:
    return ELF::R_C33_H;
  case C33::fixup_c33_m:
    return ELF::R_C33_M;
  case C33::fixup_c33_l:
    return ELF::R_C33_L;
  case C33::fixup_c33_ah:
    return ELF::R_C33_AH;
  case C33::fixup_c33_al:
    return ELF::R_C33_AL;
  case C33::fixup_c33_dh:
    return ELF::R_C33_DH;
  case C33::fixup_c33_dl:
    return ELF::R_C33_DL;
  case C33::fixup_c33_dph:
    return ELF::R_C33_DPH;
  case C33::fixup_c33_dpm:
    return ELF::R_C33_DPM;
  case C33::fixup_c33_dpl:
    return ELF::R_C33_DPL;
  case C33::fixup_c33_rh:
    return ELF::R_C33_RH;
  case C33::fixup_c33_rm:
    return ELF::R_C33_RM;
  case C33::fixup_c33_rl:
    return ELF::R_C33_RL;
  default:
    getContext().reportError(Fixup.getLoc(), "unsupported relocation");
    return ELF::R_C33_NONE;
  }
}

std::unique_ptr<MCObjectTargetWriter>
llvm::createC33ELFObjectWriter(uint8_t OSABI) {
  return std::make_unique<C33ELFObjectWriter>(OSABI);
}
