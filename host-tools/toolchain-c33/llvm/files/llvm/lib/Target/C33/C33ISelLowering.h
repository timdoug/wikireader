//===-- C33ISelLowering.h - C33 DAG lowering --------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33ISELLOWERING_H
#define LLVM_LIB_TARGET_C33_C33ISELLOWERING_H

#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/CodeGen/TargetLowering.h"

namespace llvm {

class C33Subtarget;

class C33TargetLowering : public TargetLowering {
  const C33Subtarget &Subtarget;

public:
  // The core lacks a conditional move: a select is a compare and a branch.
  // CodeGenPrepare then makes branches of selects before isel, so that
  // selects on one condition share a branch.
  bool isSelectSupported(SelectSupportKind) const override { return false; }
  // On the extended core a binary64 or binary32 value is passed and returned
  // in the general registers, word by word.
  unsigned getNumRegisters(LLVMContext &Ctx, EVT VT,
                           std::optional<MVT> RegVT = std::nullopt) const override;
  MVT getRegisterTypeForCallingConv(LLVMContext &Ctx, CallingConv::ID CC,
                                    EVT VT) const override;
  unsigned getNumRegistersForCallingConv(LLVMContext &Ctx, CallingConv::ID CC,
                                         EVT VT) const override;
  unsigned getVectorTypeBreakdownForCallingConv(
      LLVMContext &Ctx, CallingConv::ID CC, EVT VT, EVT &IntermediateVT,
      unsigned &NumIntermediates, MVT &RegisterVT) const override;
  void ReplaceNodeResults(SDNode *N, SmallVectorImpl<SDValue> &Results,
                          SelectionDAG &DAG) const override;
  SDValue PerformDAGCombine(SDNode *N, DAGCombinerInfo &DCI) const override;
  bool splitValueIntoRegisterParts(
      SelectionDAG &DAG, const SDLoc &DL, SDValue Val, SDValue *Parts,
      unsigned NumParts, MVT PartVT,
      std::optional<CallingConv::ID> CC) const override;
  SDValue
  joinRegisterPartsIntoValue(SelectionDAG &DAG, const SDLoc &DL,
                             const SDValue *Parts, unsigned NumParts,
                             MVT PartVT, EVT ValueVT,
                             std::optional<CallingConv::ID> CC) const override;
  bool isFPImmLegal(const APFloat &Imm, EVT VT,
                    bool ForCodeSize) const override;
  bool isCheapToSpeculateCttz(Type *Ty) const override;
  bool isCheapToSpeculateCtlz(Type *Ty) const override;
  bool shouldInsertFencesForAtomic(const Instruction *I) const override;
  void finalizeLowering(MachineFunction &MF) const override;
  // A compare gives an i32, and a vector compare, which legalization splits
  // into scalars, a vector of them.
  EVT getSetCCResultType(const DataLayout &DL, LLVMContext &Ctx,
                         EVT VT) const override {
    return VT.isVector() ? VT.changeVectorElementTypeToInteger() : MVT::i32;
  }
  // Short vectors sit in the low lanes of a register, and vectors of flags have
  // lanes as wide as those of the comparison.
  LegalizeTypeAction getPreferredVectorAction(MVT VT) const override {
    if (hasVectors() && VT.isFixedLengthVector() &&
        VT.getVectorNumElements() != 1 &&
        VT.getVectorElementType() != MVT::i1)
      return TypeWidenVector;
    return TargetLowering::getPreferredVectorAction(VT);
  }
  // Every shuffle is at most a vtbl.
  bool isShuffleMaskLegal(ArrayRef<int> Mask, EVT VT) const override {
    return hasVectors() && VT.is128BitVector();
  }
  // An overflow intrinsic's flag becomes a value in a register, through
  // branches; the compare it replaces is cheaper.
  bool shouldFormOverflowOp(unsigned Opcode, EVT VT,
                            bool MathUsed) const override {
    return false;
  }

  C33TargetLowering(const TargetMachine &TM, const C33Subtarget &STI);

  Register getExceptionPointerRegister(const Constant *) const override;
  Register getExceptionSelectorRegister(const Constant *) const override;

  SDValue LowerOperation(SDValue Op, SelectionDAG &DAG) const override;

  MachineBasicBlock *
  EmitInstrWithCustomInserter(MachineInstr &MI,
                              MachineBasicBlock *BB) const override;

  ConstraintType getConstraintType(StringRef Constraint) const override;
  std::pair<unsigned, const TargetRegisterClass *>
  getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                               StringRef Constraint, MVT VT) const override;

  bool isLegalAddressingMode(const DataLayout &DL, const AddrMode &AM, Type *Ty,
                             unsigned AS,
                             Instruction *I = nullptr) const override;
  bool allowsMisalignedMemoryAccesses(EVT VT, unsigned AddrSpace, Align Alignment,
                                      MachineMemOperand::Flags Flags,
                                      unsigned *Fast) const override;
  bool isLegalICmpImmediate(int64_t Imm) const override;
  AtomicExpansionKind
  shouldExpandAtomicRMWInIR(const AtomicRMWInst *RMW) const override;
  AtomicExpansionKind
  shouldExpandAtomicStoreInIR(StoreInst *SI) const override;
  bool isLegalAddImmediate(int64_t Imm) const override;
  Align getPrefLoopAlignment(MachineLoop *ML) const override;
  Register getRegisterByName(const char *RegName, LLT VT,
                             const MachineFunction &MF) const override;
  bool getPostIndexedAddressParts(SDNode *N, SDNode *Op, SDValue &Base,
                                  SDValue &Offset, ISD::MemIndexedMode &AM,
                                  SelectionDAG &DAG) const override;

private:
  bool hasVectors() const;
  void setVectorActions();
  SDValue lowerVectorOperation(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerBUILD_VECTOR(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVECTOR_SHUFFLE(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVectorSETCC(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVectorShift(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVectorElement(SDValue Op, SelectionDAG &DAG) const;
  bool replaceVectorResults(SDNode *N, SmallVectorImpl<SDValue> &Results,
                            SelectionDAG &DAG) const;
  SDValue combineVector(SDNode *N, DAGCombinerInfo &DCI) const;
  void replaceAtomic64(SDNode *N, SmallVectorImpl<SDValue> &Results,
                       SelectionDAG &DAG) const;
  SDValue LowerFormalArguments(SDValue Chain, CallingConv::ID CallConv,
                               bool IsVarArg,
                               const SmallVectorImpl<ISD::InputArg> &Ins,
                               const SDLoc &DL, SelectionDAG &DAG,
                               SmallVectorImpl<SDValue> &InVals) const override;
  SDValue LowerCall(TargetLowering::CallLoweringInfo &CLI,
                    SmallVectorImpl<SDValue> &InVals) const override;
  bool CanLowerReturn(CallingConv::ID CallConv, MachineFunction &MF,
                      bool IsVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      LLVMContext &Context, const Type *RetTy) const override;
  SDValue LowerReturn(SDValue Chain, CallingConv::ID CallConv, bool IsVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      const SmallVectorImpl<SDValue> &OutVals, const SDLoc &DL,
                      SelectionDAG &DAG) const override;

  SDValue lowerAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerFDPICAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerELFAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerBITCAST(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerFPSignOp(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerGlobalTLSAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue getThreadPointer(SelectionDAG &DAG, const SDLoc &DL) const;
  SDValue getFDPICValue(SelectionDAG &DAG, const SDLoc &DL) const;
  SDValue lowerBR_CC(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerSELECT_CC(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVASTART(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerRETURNADDR(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerFRAMEADDR(SDValue Op, SelectionDAG &DAG) const;
  SDValue emitCmp(SDValue LHS, SDValue RHS, ISD::CondCode CC, SDValue &C33CC,
                  const SDLoc &DL, SelectionDAG &DAG) const;
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33ISELLOWERING_H
