//===--- C33.h - Declare C33 target feature support -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The C types of EPSON's GCC for the S1C33 (gcc/config/c33/c33.h): alignment
// capped at a word, signed char, a 32-bit wchar_t of type long, and
// soft floating point.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_LIB_BASIC_TARGETS_C33_H
#define LLVM_CLANG_LIB_BASIC_TARGETS_C33_H

#include "clang/Basic/TargetInfo.h"
#include "clang/Basic/TargetOptions.h"
#include "llvm/Support/Compiler.h"
#include "llvm/TargetParser/Triple.h"

namespace clang {
namespace targets {

class LLVM_LIBRARY_VISIBILITY C33TargetInfo : public TargetInfo {
  static const char *const GCCRegNames[];
  bool LongCalls = false;
  // C33 Linux, with the stdint types of musl: FDPIC userland, or ELF on the
  // extended core with an MMU.
  bool IsLinux;
  bool HasMMU;

public:
  C33TargetInfo(const llvm::Triple &Triple, const TargetOptions &);

  void getTargetDefines(const LangOptions &Opts,
                        MacroBuilder &Builder) const override;

  bool isValidCPUName(StringRef Name) const override {
    return Name == "generic" || Name == "c33pe" || Name == "c33mmu";
  }
  void fillValidCPUList(SmallVectorImpl<StringRef> &Values) const override {
    Values.append({"generic", "c33pe", "c33mmu"});
  }
  bool setCPU(StringRef Name) override {
    HasMMU = Name == "c33mmu" || (Name == "generic" && getTriple().isC33MMU());
    return isValidCPUName(Name);
  }

  bool handleTargetFeatures(std::vector<std::string> &Features,
                            DiagnosticsEngine &Diags) override;
  bool hasFeature(StringRef Feature) const override {
    return Feature == "c33" || (Feature == "c33mmu" && HasMMU);
  }

  // GCC's bare-metal C33 types: int32_t, int_least32_t and char32_t are
  // long, the type of wchar_t (c33.h; GCC's default stdint types).  Linux
  // uses musl's, where they are int.
  IntType getIntTypeByWidth(unsigned BitWidth, bool IsSigned) const override {
    if (BitWidth == 32 && !IsLinux)
      return IsSigned ? SignedLong : UnsignedLong;
    return TargetInfo::getIntTypeByWidth(BitWidth, IsSigned);
  }
  IntType getLeastIntTypeByWidth(unsigned BitWidth,
                                 bool IsSigned) const override {
    if (BitWidth == 32 && !IsLinux)
      return IsSigned ? SignedLong : UnsignedLong;
    return TargetInfo::getLeastIntTypeByWidth(BitWidth, IsSigned);
  }

  ArrayRef<const char *> getGCCRegNames() const override;
  ArrayRef<TargetInfo::GCCRegAlias> getGCCRegAliases() const override {
    return {};
  }

  BuiltinVaListKind getBuiltinVaListKind() const override {
    return TargetInfo::CharPtrBuiltinVaList;
  }

  llvm::SmallVector<Builtin::InfosShard> getTargetBuiltins() const override {
    return {};
  }

  bool validateAsmConstraint(const char *&Name,
                             TargetInfo::ConstraintInfo &Info) const override {
    if (HasMMU && *Name == 'f') {
      Info.setAllowsRegister();
      return true;
    }
    return false;
  }

  std::string_view getClobbers() const override { return ""; }

  int getEHDataRegisterNumber(unsigned RegNo) const override {
    return RegNo < 2 ? 4 + static_cast<int>(RegNo) : -1;
  }

  bool hasBitIntType() const override { return true; }
  bool hasInt128Type() const override { return HasMMU; }
};

} // namespace targets
} // namespace clang

#endif // LLVM_CLANG_LIB_BASIC_TARGETS_C33_H
