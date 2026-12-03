//===-- C33MCAsmInfo.h - C33 asm properties -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCASMINFO_H
#define LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCASMINFO_H

#include "llvm/MC/MCAsmInfoELF.h"

namespace llvm {
class Triple;

class C33MCAsmInfo : public MCAsmInfoELF {
  void anchor() override;

public:
  explicit C33MCAsmInfo(const Triple &TT, const MCTargetOptions &Options);

  const MCExpr *getExprForPersonalitySymbol(const MCSymbol *Sym,
                                           unsigned Encoding,
                                           MCStreamer &Streamer) const override;
  void printSpecifierExpr(raw_ostream &OS,
                          const MCSpecifierExpr &Expr) const override;
  bool evaluateAsRelocatableImpl(const MCSpecifierExpr &Expr, MCValue &Res,
                                 const MCAssembler *Asm) const override;
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_MCTARGETDESC_C33MCASMINFO_H
