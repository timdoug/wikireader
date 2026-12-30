//===-- C33TargetTransformInfo.h - C33 cost model ---------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The costs the IR passes weigh: a select is a compare, a branch and a move,
// so a branch is not speculated into one; an immediate past six bits costs
// one or two ext words; and loops are best stepped with [%rb]+.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33TARGETTRANSFORMINFO_H
#define LLVM_LIB_TARGET_C33_C33TARGETTRANSFORMINFO_H

#include "C33Subtarget.h"
#include "C33TargetMachine.h"
#include "MCTargetDesc/C33BaseInfo.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/CodeGen/BasicTTIImpl.h"

namespace llvm {

class C33TTIImpl final : public BasicTTIImplBase<C33TTIImpl> {
  using BaseT = BasicTTIImplBase<C33TTIImpl>;
  using TTI = TargetTransformInfo;
  friend BaseT;

  const C33Subtarget *ST;
  const C33TargetLowering *TLI;

  const C33Subtarget *getST() const { return ST; }
  const C33TargetLowering *getTLI() const { return TLI; }

public:
  explicit C33TTIImpl(const C33TargetMachine *TM, const Function &F)
      : BaseT(TM, F.getDataLayout()), ST(TM->getSubtargetImpl(F)),
        TLI(ST->getTargetLowering()) {}

  InstructionCost getIntImmCost(const APInt &Imm, Type *Ty,
                                TTI::TargetCostKind CostKind) const override {
    if (Ty->getPrimitiveSizeInBits() == 0 || Ty->getPrimitiveSizeInBits() > 32)
      return TTI::TCC_Free;
    int64_t V = Imm.getSExtValue();
    return C33::extWordsForImm6(V, true) == 0 ? TTI::TCC_Free
           : C33::extWordsForImm6(V, true) == 1 ? TTI::TCC_Basic
                                                : 2 * TTI::TCC_Basic;
  }

  InstructionCost
  getIntImmCostInst(unsigned Opc, unsigned Idx, const APInt &Imm, Type *Ty,
                    TTI::TargetCostKind CostKind,
                    Instruction *Inst = nullptr) const override {
    return getIntImmCost(Imm, Ty, CostKind);
  }

  InstructionCost
  getIntImmCostIntrin(Intrinsic::ID IID, unsigned Idx, const APInt &Imm,
                      Type *Ty, TTI::TargetCostKind CostKind) const override {
    return getIntImmCost(Imm, Ty, CostKind);
  }

  // The vectorizers stay off. The vector registers are for code written with
  // vector types.
  unsigned getNumberOfRegisters(unsigned ClassID) const override {
    return ClassID == 1 ? 0 : 16;
  }
  TypeSize
  getRegisterBitWidth(TargetTransformInfo::RegisterKind K) const override {
    return K == TargetTransformInfo::RGK_Scalar ? TypeSize::getFixed(32)
                                                : TypeSize::getFixed(0);
  }

  // An extension from bytes, or a shuffle of one, sits next to the 16-bit
  // arithmetic that reads it, where the arithmetic can be narrowed to bytes
  // (C33ISelLoweringVector.cpp).
  bool isProfitableToSinkOperands(Instruction *I,
                                  SmallVectorImpl<Use *> &Ops) const override {
    if (!ST->hasVector() || !I->getType()->isVectorTy() ||
        I->getType()->getScalarSizeInBits() != 16)
      return false;
    switch (I->getOpcode()) {
    case Instruction::Add:
    case Instruction::Sub:
    case Instruction::Mul:
      break;
    default:
      return false;
    }
    // The operands from an extension down to this instruction, innermost first.
    for (Use &U : I->operands()) {
      SmallVector<Use *, 4> Chain;
      for (Use *V = &U; Chain.size() != 4;) {
        Chain.push_back(V);
        auto *D = dyn_cast<Instruction>(V->get());
        if (!D)
          break;
        if (isa<ZExtInst>(D)) {
          if (D->getOperand(0)->getType()->getScalarSizeInBits() == 8)
            Ops.append(Chain.rbegin(), Chain.rend());
          break;
        }
        if (!isa<ShuffleVectorInst>(D) &&
            !(D->getOpcode() == Instruction::Add &&
              isa<Constant>(D->getOperand(1))))
          break;
        V = &D->getOperandUse(0);
      }
    }
    return !Ops.empty();
  }

  // Loops step pointers with [%rb]+ loads and stores.
  TTI::AddressingModeKind
  getPreferredAddressingMode(const Loop *L, ScalarEvolution *SE) const override {
    return TTI::AMK_PostIndexed;
  }

  InstructionCost getCmpSelInstrCost(
      unsigned Opcode, Type *ValTy, Type *CondTy, CmpInst::Predicate VecPred,
      TTI::TargetCostKind CostKind,
      TTI::OperandValueInfo Op1Info = {TTI::OK_AnyValue, TTI::OP_None},
      TTI::OperandValueInfo Op2Info = {TTI::OK_AnyValue, TTI::OP_None},
      const Instruction *I = nullptr) const override {
    if (Opcode == Instruction::Select && !ValTy->isVectorTy())
      return TTI::TCC_Expensive;
    return BaseT::getCmpSelInstrCost(Opcode, ValTy, CondTy, VecPred, CostKind,
                                     Op1Info, Op2Info, I);
  }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33TARGETTRANSFORMINFO_H
