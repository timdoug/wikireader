//===-- C33MCTargetDesc.h - C33 target descriptions -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCTARGETDESC_H
#define LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCTARGETDESC_H

#include "llvm/ADT/StringRef.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/Support/DataTypes.h"
#include <memory>

namespace llvm {
class MCAsmBackend;
class MCCodeEmitter;
class MCContext;
class MCInstrInfo;
class MCObjectTargetWriter;
class MCSubtargetInfo;
class MCTargetOptions;
class Target;
class Triple;

MCCodeEmitter *createC33MCCodeEmitter(const MCInstrInfo &MCII, MCContext &Ctx);

MCAsmBackend *createC33AsmBackend(const Target &T, const MCSubtargetInfo &STI,
                                  const MCRegisterInfo &MRI,
                                  const MCTargetOptions &Options);

std::unique_ptr<MCObjectTargetWriter> createC33ELFObjectWriter(uint8_t OSABI);

namespace C33 {
// The opcode a branch, jump or call relaxes to: its form with one more ext
// word, or 0 if it has two already.
unsigned getRelaxedOpcode(unsigned Opcode);
// The number of ext words before the final word of a long branch form.
unsigned getLongFormExtWords(unsigned Opcode);
} // namespace C33

namespace C33_MC {
// The processor of a triple: c33mmu-*-* selects the extended core.
StringRef selectCPU(const Triple &TT, StringRef CPU);
} // namespace C33_MC

} // namespace llvm

#define GET_REGINFO_ENUM
#include "C33GenRegisterInfo.inc"

#define GET_INSTRINFO_ENUM
#define GET_INSTRINFO_MC_HELPER_DECLS
#include "C33GenInstrInfo.inc"

#define GET_SUBTARGETINFO_ENUM
#include "C33GenSubtargetInfo.inc"

#endif // LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCTARGETDESC_H
