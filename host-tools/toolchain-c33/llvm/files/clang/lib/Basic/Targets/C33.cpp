//===--- C33.cpp - Implement C33 target feature support -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33.h"
#include "clang/Basic/MacroBuilder.h"
#include "llvm/ADT/StringRef.h"
#include <string>

using namespace clang;
using namespace clang::targets;

C33TargetInfo::C33TargetInfo(const llvm::Triple &Triple, const TargetOptions &)
    : TargetInfo(Triple), IsLinux(Triple.isOSLinux()),
      HasMMU(Triple.isC33MMU()) {
  resetDataLayout();
  // gcc/config/c33/c33.h: BIGGEST_ALIGNMENT is 32.
  LongLongAlign = 32;
  Int128Align = 32;
  DoubleAlign = 32;
  LongDoubleWidth = 64;
  LongDoubleAlign = 32;
  LongDoubleFormat = &llvm::APFloat::IEEEdouble();
  SuitableAlign = 32;
  DefaultAlignForAttributeAligned = 32;
  // A vector in a record is aligned to a word (BIGGEST_FIELD_ALIGNMENT).
  MaxVectorAlign = 32;
  // An _Atomic of eight bytes is aligned to eight (gcc/ABI.md, "Atomics").
  MaxAtomicPromoteWidth = MaxAtomicInlineWidth = 64;
  SizeType = UnsignedInt;
  PtrDiffType = SignedInt;
  IntPtrType = SignedInt;
  WCharType = SignedLong;
  WIntType = UnsignedInt;
  Char16Type = UnsignedShort;
  Char32Type = IsLinux ? UnsignedInt : UnsignedLong;
  // Bit-fields have the generic layout: elfos.h sets PCC_BITFIELD_TYPE_MATTERS
  // for every C33 configuration of GCC.
}

// GCC's names, the special registers included: inline assembly clobbers
// %alr and %ahr around mlt.w.
const char *const C33TargetInfo::GCCRegNames[] = {
    "r0",  "r1",  "r2",  "r3",  "r4",  "r5",   "r6",   "r7",  "r8",
    "r9",  "r10", "r11", "r12", "r13", "r14",  "r15",  "sp",  "psr",
    "alr", "ahr", "lco", "lsa", "lea", "sor",  "ttbr", "dp",  "idir",
    "dbbr", "usp", "ssp", "pc",
    "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
    "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
    "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7",
    "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15",
    "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7",
    "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15"};

ArrayRef<const char *> C33TargetInfo::getGCCRegNames() const {
  auto Names = llvm::ArrayRef(GCCRegNames);
  return HasMMU ? Names : Names.drop_back(3 * 16);
}

bool C33TargetInfo::handleTargetFeatures(std::vector<std::string> &Features,
                                         DiagnosticsEngine &Diags) {
  for (const std::string &F : Features)
    if (F == "+long-calls")
      LongCalls = true;
  return true;
}

void C33TargetInfo::getTargetDefines(const LangOptions &Opts,
                                     MacroBuilder &Builder) const {
  // gcc/config/c33/c33.h: TARGET_CPU_CPP_BUILTINS.
  Builder.defineMacro("__c33");
  Builder.defineMacro("__c33__");
  Builder.defineMacro("__c33pe__");
  if (HasMMU)
    Builder.defineMacro("__c33mmu__");
  else
    Builder.defineMacro("__NO_FPU__");
  if (IsLinux) {
    // gcc/config/c33/linux.h: FDPIC on uClinux, data through %r15.
    // linux-mmu.h: ELF, data through __dp too.
    if (!getTriple().isC33MMU()) {
      Builder.defineMacro("__uClinux__");
      Builder.defineMacro("__FDPIC__");
      Builder.defineMacro("__C33_FDPIC__");
    }
    Builder.defineMacro("__C33_SEP_DATA__");
    // musl's int_fast16_t is int; clang's generic choice is short.
    for (const char *P : {"__INT_FAST16", "__UINT_FAST16"}) {
      bool S = P[2] == 'I';
      std::string Pre = P;
      for (const char *Suffix : {"_TYPE__", "_MAX__", "_WIDTH__", "_FMTd__",
                                 "_FMTi__", "_FMTo__", "_FMTu__", "_FMTx__",
                                 "_FMTX__"})
        Builder.undefineMacro(Pre + Suffix);
      Builder.defineMacro(Pre + "_TYPE__", S ? "int" : "unsigned int");
      Builder.defineMacro(Pre + "_MAX__", S ? "2147483647" : "4294967295U");
      if (S) {
        Builder.defineMacro(Pre + "_WIDTH__", "32");
        Builder.defineMacro(Pre + "_FMTd__", "\"d\"");
        Builder.defineMacro(Pre + "_FMTi__", "\"i\"");
      } else {
        for (const char *F : {"o", "u", "x", "X"})
          Builder.defineMacro(Pre + "_FMT" + F + "__",
                              std::string("\"") + F + "\"");
      }
    }
    return;
  }
  Builder.defineMacro("__C33_EDDA32__");

  // GCC's int_fast8_t and int_fast16_t are int; clang's generic choice is the
  // least type of the width.
  for (const char *W : {"8", "16"}) {
    std::string S = std::string("__INT_FAST") + W, U = std::string("__UINT_FAST") + W;
    for (const char *Suffix : {"_TYPE__", "_MAX__", "_WIDTH__", "_FMTd__", "_FMTi__"})
      Builder.undefineMacro(S + Suffix);
    for (const char *Suffix : {"_TYPE__", "_MAX__", "_FMTo__", "_FMTu__", "_FMTx__", "_FMTX__"})
      Builder.undefineMacro(U + Suffix);
    Builder.defineMacro(S + "_TYPE__", "int");
    Builder.defineMacro(S + "_MAX__", "2147483647");
    Builder.defineMacro(S + "_WIDTH__", "32");
    Builder.defineMacro(S + "_FMTd__", "\"d\"");
    Builder.defineMacro(S + "_FMTi__", "\"i\"");
    Builder.defineMacro(U + "_TYPE__", "unsigned int");
    Builder.defineMacro(U + "_MAX__", "4294967295U");
    Builder.defineMacro(U + "_FMTo__", "\"o\"");
    Builder.defineMacro(U + "_FMTu__", "\"u\"");
    Builder.defineMacro(U + "_FMTx__", "\"x\"");
    Builder.defineMacro(U + "_FMTX__", "\"X\"");
  }

  // int32_t is long and int_fast32_t int; clang's generic choices are int
  // (exact width) and the least type (fast).
  auto Redefine = [&](StringRef Prefix, const char *Type, const char *Len,
                      bool Signed, const char *Suffix) {
    std::string P = Prefix.str();
    Builder.undefineMacro(P + "_TYPE__");
    Builder.defineMacro(P + "_TYPE__", Type);
    for (const char *F : {"d", "i", "o", "u", "x", "X"}) {
      bool SignedFmt = F[0] == 'd' || F[0] == 'i';
      if (SignedFmt != Signed)
        continue;
      Builder.undefineMacro(P + "_FMT" + F + "__");
      Builder.defineMacro(P + "_FMT" + F + "__",
                          std::string("\"") + Len + F + "\"");
    }
    if (Suffix) {
      Builder.undefineMacro(P + "_C_SUFFIX__");
      Builder.defineMacro(P + "_C_SUFFIX__", Suffix);
    }
  };
  Redefine("__INT32", "long int", "l", true, "L");
  Redefine("__UINT32", "long unsigned int", "l", false, "UL");
  Redefine("__INT_FAST32", "int", "", true, nullptr);
  Redefine("__UINT_FAST32", "unsigned int", "", false, nullptr);
}
