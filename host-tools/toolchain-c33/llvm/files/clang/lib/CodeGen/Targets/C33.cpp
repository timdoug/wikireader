//===- C33.cpp ------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The C33 calling convention of EPSON's GCC (host-tools/toolchain-c33/gcc/
// ABI.md).  What reaches LLVM:
//
// - A record GCC gives a scalar mode -- 1, 2, 4 or 8 bytes, aligned to that
//   mode (STRICT_ALIGNMENT), capped at a word -- travels in registers like
//   the integer of its size; a record of one float or double like that
//   float or double, so a double's slot rules apply to it.
// - Any other record is copied onto the stack by value (byval), outside the
//   argument registers.
// - A complex value travels as one integer of its size, so a 16-byte one
//   may start in %r9 and run on to %r12; GCC passes its DCmode that way.
// - A result larger than 8 bytes, or of a record without a scalar mode, is
//   returned through a hidden pointer, the first argument.
//
// In the C33 Linux ELF ABI (c33mmu), also:
//
// - An integer vector of 1, 2, 4 or 8 bytes travels as the integer of that
//   size. An 8-byte one is aligned to a register pair: %r6:%r7 or %r8:%r9,
//   and otherwise the stack. Other vectors have BLKmode.
// - A complex value of any size travels as described above.
//
//===----------------------------------------------------------------------===//

#include "ABIInfoImpl.h"
#include "TargetInfo.h"

using namespace clang;
using namespace clang::CodeGen;

namespace {

class C33ABIInfo : public DefaultABIInfo {
public:
  C33ABIInfo(CodeGenTypes &CGT) : DefaultABIInfo(CGT) {}

  void computeInfo(CGFunctionInfo &FI) const override {
    if (!getCXXABI().classifyReturnType(FI))
      FI.getReturnInfo() = classifyReturnType(FI.getReturnType());
    // The next argument register, for the vectors that skip one.
    unsigned Slot = FI.getReturnInfo().isIndirect();
    for (auto &I : FI.arguments()) {
      I.info = classifyArgumentType(I.type);
      if (!isMMU())
        continue;
      QualType Ty = I.type;
      bool Pair = Ty->isVectorType() && getContext().getTypeSize(Ty) == 64;
      if (Pair && I.info.isDirect() && Slot < 4 && Slot % 2) {
        I.info = ABIArgInfo::getDirect(I.info.getCoerceToType(), 0,
                                       llvm::Type::getInt32Ty(getVMContext()));
        ++Slot;
      }
      Slot += slotsFor(Ty, I.info, Slot);
    }
  }

  RValue EmitVAArg(CodeGenFunction &CGF, Address VAListAddr, QualType Ty,
                   AggValueSlot Slot) const override;

private:
  bool isMMU() const { return getTarget().getTriple().isC33MMU(); }
  // The argument registers an argument uses, starting with register SLOT.
  unsigned slotsFor(QualType Ty, const ABIArgInfo &Info, unsigned Slot) const;
  ABIArgInfo classifyArgumentType(QualType Ty) const;
  ABIArgInfo classifyReturnType(QualType Ty) const;
  // The LLVM type a record with a scalar mode travels as, or null if GCC
  // gives the record BLKmode.
  llvm::Type *scalarModeType(QualType Ty) const;
  // The same for a vector.
  llvm::Type *vectorModeType(QualType Ty) const;
};

} // namespace

llvm::Type *C33ABIInfo::scalarModeType(QualType Ty) const {
  ASTContext &Ctx = getContext();
  uint64_t Size = Ctx.getTypeSize(Ty);
  uint64_t Align = Ctx.getTypeAlign(Ty);
  if (Size != 8 && Size != 16 && Size != 32 && Size != 64)
    return nullptr;
  // The mode's alignment, which BIGGEST_ALIGNMENT caps at a word.
  if (Align < std::min<uint64_t>(Size, 32))
    return nullptr;
  // A record of one float or double has that mode.
  if (const Type *Elt = isSingleElementStruct(Ty, Ctx))
    if (Elt->isRealFloatingType() && Ctx.getTypeSize(Elt) == Size)
      return CGT.ConvertType(QualType(Elt, 0));
  return llvm::IntegerType::get(getVMContext(), Size);
}

llvm::Type *C33ABIInfo::vectorModeType(QualType Ty) const {
  uint64_t Size = getContext().getTypeSize(Ty);
  if (Ty->castAs<VectorType>()->getElementType()->isFloatingType() ||
      Size > 64 || !llvm::isPowerOf2_64(Size))
    return nullptr;
  return llvm::IntegerType::get(getVMContext(), Size);
}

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

  if (isMMU() && Ty->isAnyComplexType())
    return ABIArgInfo::getDirect(llvm::IntegerType::get(
        getVMContext(), getContext().getTypeSize(Ty)));
  if (isMMU() && Ty->isVectorType()) {
    if (llvm::Type *T = vectorModeType(Ty))
      return ABIArgInfo::getDirect(T);
    return ABIArgInfo::getIndirect(CharUnits::fromQuantity(4),
                                   getDataLayout().getAllocaAddrSpace(),
                                   /*ByVal=*/true);
  }

  if (isAggregateTypeForABI(Ty)) {
    if (CGCXXABI::RecordArgABI RAA = getRecordArgABI(Ty, getCXXABI()))
      return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace(),
                                     RAA == CGCXXABI::RAA_DirectInMemory);
    if (isEmptyRecord(getContext(), Ty, true))
      return ABIArgInfo::getIgnore();
    if (llvm::Type *T = scalarModeType(Ty))
      return ABIArgInfo::getDirect(T);
    return ABIArgInfo::getIndirect(CharUnits::fromQuantity(4),
                                   getDataLayout().getAllocaAddrSpace(),
                                   /*ByVal=*/true);
  }

  if (Ty->isAnyComplexType()) {
    uint64_t Size = getContext().getTypeSize(Ty);
    return ABIArgInfo::getDirect(
        llvm::IntegerType::get(getVMContext(), Size));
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
  if (isMMU() && Ty->isAnyComplexType() && Size <= 64)
    return ABIArgInfo::getDirect(llvm::IntegerType::get(getVMContext(), Size));
  if (isMMU() && Ty->isVectorType()) {
    if (llvm::Type *T = vectorModeType(Ty))
      return ABIArgInfo::getDirect(T);
    return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace());
  }
  if (isAggregateTypeForABI(Ty)) {
    if (isEmptyRecord(getContext(), Ty, true))
      return ABIArgInfo::getIgnore();
    if (llvm::Type *T = scalarModeType(Ty))
      return ABIArgInfo::getDirect(T);
    return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace());
  }

  if (Size > 64)
    return getNaturalAlignIndirect(Ty, getDataLayout().getAllocaAddrSpace());

  if (Ty->isAnyComplexType())
    return ABIArgInfo::getDirect(llvm::IntegerType::get(getVMContext(), Size));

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
};
} // namespace

std::unique_ptr<TargetCodeGenInfo>
CodeGen::createC33TargetCodeGenInfo(CodeGenModule &CGM) {
  return std::make_unique<C33TargetCodeGenInfo>(CGM.getTypes());
}
