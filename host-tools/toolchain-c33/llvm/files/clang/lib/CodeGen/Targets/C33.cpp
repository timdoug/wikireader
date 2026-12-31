//===- C33.cpp ------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The C33 calling convention of EPSON's GCC (host-tools/toolchain-c33/gcc/
// ABI.md). GCC passes an argument by the machine mode of the type:
//
// - A record or array has the mode of a member of the same size, or else the
//   integer mode of its size, up to 8 bytes. A record with BLKmode, for want
//   of such a mode, alignment or a member with a mode, is copied onto the
//   stack by value (byval), outside the argument registers.
// - An integer vector of up to 16 bytes has the integer mode of that size.
//   Other vectors have BLKmode.
// - A complex value travels as one integer of the same size, so a 16-byte one
//   may start in %r9 and run on to %r12.
// - An argument starts at a register slot aligned to the type: %r6 or %r8
//   for 8 bytes, %r6 alone for 16. Only vectors and records with an aligned
//   attribute are aligned to more than a word.
// - A result larger than 8 bytes, or with BLKmode, is returned through a
//   hidden pointer, the first argument.
//
//===----------------------------------------------------------------------===//

#include "ABIInfoImpl.h"
#include "TargetInfo.h"
#include "clang/AST/RecordLayout.h"
#include "clang/Basic/TargetInfo.h"

using namespace clang;
using namespace clang::CodeGen;

namespace {

class C33ABIInfo : public DefaultABIInfo {
public:
  C33ABIInfo(CodeGenTypes &CGT) : DefaultABIInfo(CGT) {}

  void computeInfo(CGFunctionInfo &FI) const override;

  RValue EmitVAArg(CodeGenFunction &CGF, Address VAListAddr, QualType Ty,
                   AggValueSlot Slot) const override;

private:
  // The machine mode of a type in GCC.
  struct Mode {
    llvm::Type *Ty = nullptr; // the type it travels as, null for BLKmode
    uint64_t Align = 8;       // the alignment of the mode, in bits
    // BLKmode that a containing record has too. BLKmode for want of
    // alignment alone is confined to the type itself.
    bool Forces = false;
  };
  Mode getMode(QualType Ty) const;
  Mode getRecordMode(const RecordDecl *RD, uint64_t Size, uint64_t Align) const;
  Mode getIntegerMode(uint64_t Size) const;
  // A mode of a type with ALIGN, which can be too small for it.
  Mode checkAlign(Mode M, uint64_t Align) const;

  unsigned slotsFor(QualType Ty, const ABIArgInfo &Info, unsigned Slot) const;
  ABIArgInfo classifyArgumentType(QualType Ty) const;
  ABIArgInfo classifyReturnType(QualType Ty) const;
};

} // namespace

C33ABIInfo::Mode C33ABIInfo::getIntegerMode(uint64_t Size) const {
  if (Size != 8 && Size != 16 && Size != 32 && Size != 64)
    return {nullptr, 8, true};
  // BIGGEST_ALIGNMENT is a word.
  return {llvm::IntegerType::get(getVMContext(), Size),
          std::min<uint64_t>(Size, 32)};
}

C33ABIInfo::Mode C33ABIInfo::checkAlign(Mode M, uint64_t Align) const {
  if (M.Ty && Align < M.Align)
    return {nullptr, 8, false};
  return M;
}

// compute_record_mode in GCC. A base class counts as a member.
C33ABIInfo::Mode C33ABIInfo::getRecordMode(const RecordDecl *RD, uint64_t Size,
                                           uint64_t Align) const {
  ASTContext &Ctx = getContext();
  Mode Whole;
  // Visit a member of FieldSize bits; false when it forces BLKmode.
  auto Visit = [&](Mode M, uint64_t FieldSize) {
    if (!FieldSize)
      return true;
    if (!M.Ty && M.Forces)
      return false;
    if (FieldSize == Size && M.Ty && !Whole.Ty)
      Whole = M;
    return true;
  };

  if (const auto *CXXRD = dyn_cast<CXXRecordDecl>(RD))
    for (const CXXBaseSpecifier &B : CXXRD->bases()) {
      const auto *Base = B.getType()->castAsCXXRecordDecl();
      if (Base->isEmpty())
        continue;
      const ASTRecordLayout &L = Ctx.getASTRecordLayout(Base);
      uint64_t BaseSize = Ctx.toBits(L.getNonVirtualSize());
      if (!Visit(getRecordMode(Base, BaseSize,
                               Ctx.toBits(L.getNonVirtualAlignment())),
                 BaseSize))
        return {nullptr, 8, true};
    }
  for (const FieldDecl *FD : RD->fields()) {
    QualType T = FD->getType();
    if (T->isIncompleteArrayType())
      return {nullptr, 8, true};
    // A bit-field has an integer mode, and one of the whole size is an integer.
    if (FD->isBitField()) {
      Visit(getIntegerMode(FD->getBitWidthValue()), FD->getBitWidthValue());
      continue;
    }
    if (!Visit(getMode(T), Ctx.getTypeSize(T)))
      return {nullptr, 8, true};
  }

  // The widest member of a union gives an integer mode only.
  if (!Whole.Ty || (RD->isUnion() && !Whole.Ty->isIntegerTy()))
    Whole = getIntegerMode(Size);
  return checkAlign(Whole, Align);
}

C33ABIInfo::Mode C33ABIInfo::getMode(QualType Ty) const {
  ASTContext &Ctx = getContext();
  uint64_t Size = Ctx.getTypeSize(Ty);

  if (const auto *VT = Ty->getAs<VectorType>()) {
    if (VT->getElementType()->isFloatingType() || Size > 128 ||
        !llvm::isPowerOf2_64(Size))
      return {nullptr, 8, true};
    return {llvm::IntegerType::get(getVMContext(), Size),
            std::min<uint64_t>(Size, 32)};
  }
  if (const auto *CT = Ty->getAs<ComplexType>())
    return {llvm::IntegerType::get(getVMContext(), Size),
            std::min<uint64_t>(Ctx.getTypeSize(CT->getElementType()), 32)};
  if (const ConstantArrayType *AT = Ctx.getAsConstantArrayType(Ty)) {
    Mode Elt = getMode(AT->getElementType());
    if (!Elt.Ty && Elt.Forces)
      return Elt;
    Mode M = AT->getZExtSize() == 1 ? Elt : getIntegerMode(Size);
    if (!M.Ty)
      return {nullptr, 8, true};
    return checkAlign(M, Ctx.getTypeAlign(Ty));
  }
  if (const auto *RD = Ty->getAsRecordDecl())
    return getRecordMode(RD, Size, Ctx.getTypeAlign(Ty));
  if (Ty->isRealFloatingType())
    return {CGT.ConvertType(Ty), 32};
  return getIntegerMode(Size);
}

void C33ABIInfo::computeInfo(CGFunctionInfo &FI) const {
  if (!getCXXABI().classifyReturnType(FI))
    FI.getReturnInfo() = classifyReturnType(FI.getReturnType());
  // The next argument register, for the arguments that skip some.
  unsigned Slot = FI.getReturnInfo().isIndirect();
  // The last named argument of a variadic function is on the stack with the
  // anonymous ones, in the next word.
  unsigned Named = FI.isVariadic() ? FI.getNumRequiredArgs() - 1 : FI.arg_size();
  for (auto [N, I] : llvm::enumerate(FI.arguments())) {
    I.info = classifyArgumentType(I.type);
    if (N >= Named)
      continue;
    // C33ext passes scalar FP values (including records with that
    // machine mode) in an independent bank. They neither align nor
    // consume the integer argument cursor, even if the bank is full.
    QualType Ty = I.type;
    if (I.info.isDirect() && getTarget().hasFeature("c33mmu")) {
      llvm::Type *T = I.info.getCoerceToType();
      if (T ? T->isFloatTy() || T->isDoubleTy()
            : Ty->isRealFloatingType() && getContext().getTypeSize(Ty) <= 64)
        continue;
    }
    // A vector outside a record is aligned to the whole size in GCC.
    unsigned Words = (Ty->isVectorType() ? getContext().getTypeSize(Ty)
                                         : getContext().getTypeAlign(Ty)) /
                     32;
    if (I.info.isDirect() && Words > 1 && Slot < 4 && Slot % Words) {
      unsigned Skip = Words - Slot % Words;
      llvm::Type *Pad = llvm::Type::getInt32Ty(getVMContext());
      if (Skip > 1)
        Pad = llvm::ArrayType::get(Pad, Skip);
      I.info = ABIArgInfo::getDirect(I.info.getCoerceToType(), 0, Pad);
      Slot += Skip;
    }
    Slot += slotsFor(I.type, I.info, Slot);
  }
}

// The argument registers an argument uses, starting with register SLOT.
unsigned C33ABIInfo::slotsFor(QualType Ty, const ABIArgInfo &Info,
                              unsigned Slot) const {
  if (Info.isIgnore() || (Info.isIndirect() && Info.getIndirectByVal()))
    return 0;
  if (Info.isIndirect())
    return 1;
  // The coerced type is null when it is the type of the argument.
  llvm::Type *T = Info.getCoerceToType();
  bool IsDouble = T ? T->isDoubleTy()
                    : Ty->isRealFloatingType() &&
                          getContext().getTypeSize(Ty) == 64;
  // A double that would start in %r9 is on the stack, and %r9 stays free.
  if (IsDouble && Slot >= 3)
    return 0;
  return llvm::divideCeil(getContext().getTypeSize(Ty), 32);
}

ABIArgInfo C33ABIInfo::classifyArgumentType(QualType Ty) const {
  Ty = useFirstFieldIfTransparentUnion(Ty);

  if (isAggregateTypeForABI(Ty) || Ty->isVectorType()) {
    if (CGCXXABI::RecordArgABI RAA = getRecordArgABI(Ty, getCXXABI()))
      return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace(),
                                     RAA == CGCXXABI::RAA_DirectInMemory);
    // An empty class of C++ has a byte, which is passed. In C the size is 0.
    if (getContext().getTypeSize(Ty) == 0)
      return ABIArgInfo::getIgnore();
    if (llvm::Type *T = getMode(Ty).Ty)
      return ABIArgInfo::getDirect(T);
    return ABIArgInfo::getIndirect(CharUnits::fromQuantity(4),
                                   getDataLayout().getAllocaAddrSpace(),
                                   /*ByVal=*/true);
  }

  if (const auto *EIT = Ty->getAs<BitIntType>())
    if (EIT->getNumBits() > 64)
      return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace(),
                                     /*ByVal=*/true);

  if (isPromotableIntegerTypeForABI(Ty))
    return ABIArgInfo::getExtend(Ty);
  return ABIArgInfo::getDirect();
}

ABIArgInfo C33ABIInfo::classifyReturnType(QualType Ty) const {
  if (Ty->isVoidType())
    return ABIArgInfo::getIgnore();

  uint64_t Size = getContext().getTypeSize(Ty);
  bool Aggregate = isAggregateTypeForABI(Ty) || Ty->isVectorType();
  if (Aggregate && isEmptyRecord(getContext(), Ty, true))
    return ABIArgInfo::getIgnore();
  if (Size > 64)
    return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace());
  if (Aggregate) {
    if (llvm::Type *T = getMode(Ty).Ty)
      return ABIArgInfo::getDirect(T);
    return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace());
  }

  // The callee extends a narrow result (ld.b %r4,%r4).
  if (isPromotableIntegerTypeForABI(Ty))
    return ABIArgInfo::getExtend(Ty);
  return ABIArgInfo::getDirect();
}

// Every anonymous argument is on the stack, in word slots, records by value.
RValue C33ABIInfo::EmitVAArg(CodeGenFunction &CGF, Address VAListAddr,
                             QualType Ty, AggValueSlot Slot) const {
  return emitVoidPtrVAArg(CGF, VAListAddr, Ty, /*IsIndirect=*/false,
                          getContext().getTypeInfoInChars(Ty),
                          CharUnits::fromQuantity(4),
                          /*AllowHigherAlign=*/false, Slot);
}

namespace {
class C33TargetCodeGenInfo : public TargetCodeGenInfo {
public:
  C33TargetCodeGenInfo(CodeGenTypes &CGT)
      : TargetCodeGenInfo(std::make_unique<C33ABIInfo>(CGT)) {}

  // A const object of a class with a constructor is in read-only data if its
  // initializer is constant, and in writable data otherwise. Only the file
  // that defines it shows which, so a declaration gets the large code model:
  // C33ISelLowering.cpp then uses the offset from __dp that reaches both.
  void setTargetAttributes(const Decl *D, llvm::GlobalValue *GV,
                           CodeGen::CodeGenModule &CGM) const override {
    auto *Var = dyn_cast<llvm::GlobalVariable>(GV);
    auto *VD = dyn_cast_or_null<VarDecl>(D);
    if (Var && VD && Var->isDeclaration() && !Var->isConstant() &&
        CGM.getContext().getBaseElementType(VD->getType()).isConstQualified())
      Var->setCodeModel(llvm::CodeModel::Large);
  }
};
} // namespace

std::unique_ptr<TargetCodeGenInfo>
CodeGen::createC33TargetCodeGenInfo(CodeGenModule &CGM) {
  return std::make_unique<C33TargetCodeGenInfo>(CGM.getTypes());
}
