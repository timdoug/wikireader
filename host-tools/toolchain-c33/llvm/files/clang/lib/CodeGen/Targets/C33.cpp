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
    for (auto &I : FI.arguments())
      I.info = classifyArgumentType(I.type);
  }

  RValue EmitVAArg(CodeGenFunction &CGF, Address VAListAddr, QualType Ty,
                   AggValueSlot Slot) const override;

private:
  ABIArgInfo classifyArgumentType(QualType Ty) const;
  ABIArgInfo classifyReturnType(QualType Ty) const;
  // The LLVM type a record with a scalar mode travels as, or null if GCC
  // gives the record BLKmode.
  llvm::Type *scalarModeType(QualType Ty) const;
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

ABIArgInfo C33ABIInfo::classifyArgumentType(QualType Ty) const {
  Ty = useFirstFieldIfTransparentUnion(Ty);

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
