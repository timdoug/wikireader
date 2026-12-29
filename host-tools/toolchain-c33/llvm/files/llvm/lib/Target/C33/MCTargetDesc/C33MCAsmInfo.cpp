//===-- C33MCAsmInfo.cpp - C33 asm properties -----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33MCAsmInfo.h"
#include "C33BaseInfo.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/MCValue.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Triple.h"

using namespace llvm;

void C33MCAsmInfo::anchor() {}

C33MCAsmInfo::C33MCAsmInfo(const Triple &TT, const MCTargetOptions &Options)
    : MCAsmInfoELF(Options) {
  IsLittleEndian = true;
  CodePointerSize = 4;
  CalleeSaveStackSlotSize = 4;
  // gas comments start with ';'; '#' starts one at the start of a line.
  CommentString = ";";
  // And gas separates statements on a line with a backquote (the kernel's
  // ASM_NL).
  SeparatorString = "`";
  InternalSymbolPrefix = ".L";
  Data16bitsDirective = "\t.short\t";
  Data32bitsDirective = "\t.long\t";
  Data64bitsDirective = nullptr;
  ZeroDirective = "\t.space\t";
  UsesELFSectionDirectiveForBSS = true;
  SupportsDebugInformation = true;
  ExceptionsType = ExceptionHandling::DwarfCFI;
  MinInstAlignment = 2;
}

const MCExpr *C33MCAsmInfo::getExprForPersonalitySymbol(
    const MCSymbol *Sym, unsigned Encoding, MCStreamer &Streamer) const {
  if ((Encoding & 0x70) == dwarf::DW_EH_PE_datarel) {
    MCContext &Ctx = Streamer.getContext();
    return MCSpecifierExpr::create(MCSymbolRefExpr::create(Sym, Ctx),
                                   C33::S_DPREL, Ctx);
  }
  return MCAsmInfoELF::getExprForPersonalitySymbol(Sym, Encoding, Streamer);
}

void C33MCAsmInfo::printSpecifierExpr(raw_ostream &OS,
                                      const MCSpecifierExpr &Expr) const {
  const char *Suffix = nullptr, *Function = nullptr;
  switch (Expr.getSpecifier()) {
  case C33::S_H:       Suffix = "h"; break;
  case C33::S_M:       Suffix = "m"; break;
  case C33::S_L:       Suffix = "l"; break;
  case C33::S_RH:      Suffix = "rh"; break;
  case C33::S_RM:      Suffix = "rm"; break;
  case C33::S_RL:      Suffix = "rl"; break;
  case C33::S_AH:      Suffix = "ah"; break;
  case C33::S_AL:      Suffix = "al"; break;
  case C33::S_DOFF_HI: Function = "doff_hi"; break;
  case C33::S_DOFF_LO: Function = "doff_lo"; break;
  case C33::S_DPOFF_H: Function = "dpoff_h"; break;
  case C33::S_DPOFF_M: Function = "dpoff_m"; break;
  case C33::S_DPOFF_L: Function = "dpoff_l"; break;
  case C33::S_DPREL:  Function = "dprel"; break;
  case C33::S_FUNCDESC: Function = "funcdesc"; break;
  case C33::S_TLSLE:   Function = "tlsle"; break;
  case C33::S_TLSIE:   Function = "tlsie"; break;
  case C33::S_TLSMOD:  Function = "tlsmod"; break;
  case C33::S_TLSOFF:  Function = "tlsoff"; break;
  default:
    break;
  }
  if (Function) {
    OS << Function << '(';
    printExpr(OS, *Expr.getSubExpr());
    OS << ')';
    return;
  }
  // In gas, "sym+4@h" means (sym+4)@h.
  printExpr(OS, *Expr.getSubExpr());
  if (Suffix)
    OS << '@' << Suffix;
}

bool C33MCAsmInfo::evaluateAsRelocatableImpl(const MCSpecifierExpr &Expr,
                                             MCValue &Res,
                                             const MCAssembler *Asm) const {
  if (!Expr.getSubExpr()->evaluateAsRelocatable(Res, Asm))
    return false;
  Res.setSpecifier(Expr.getSpecifier());
  // A relocation operator applied to a constant is still a relocation for
  // the ext words to hold; keep it unresolved only if it names a symbol.
  return true;
}
