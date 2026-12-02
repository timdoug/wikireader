//===-- C33MachineFunctionInfo.h - C33 per-function state ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33MACHINEFUNCTIONINFO_H
#define LLVM_LIB_TARGET_C33_C33MACHINEFUNCTIONINFO_H

#include "llvm/CodeGen/MachineFunction.h"

namespace llvm {

class C33MachineFunctionInfo : public MachineFunctionInfo {
  // The fixed object at the first anonymous argument of a variadic function.
  int VarArgsFrameIndex = 0;
  // The register holding the hidden result pointer, returned in %r4.
  Register SRetReturnReg;
  // The highest callee-saved register pushn saves, or -1.
  int SavedHighest = -1;
  // FDPIC: the copy of %r15, the module's data pointer, taken at entry.
  Register FDPICReg;

public:
  C33MachineFunctionInfo(const Function &F, const TargetSubtargetInfo *STI) {}

  MachineFunctionInfo *
  clone(BumpPtrAllocator &Allocator, MachineFunction &DestMF,
        const DenseMap<MachineBasicBlock *, MachineBasicBlock *> &Src2DstMBB)
      const override {
    return DestMF.cloneInfo<C33MachineFunctionInfo>(*this);
  }

  int getVarArgsFrameIndex() const { return VarArgsFrameIndex; }
  void setVarArgsFrameIndex(int FI) { VarArgsFrameIndex = FI; }
  Register getSRetReturnReg() const { return SRetReturnReg; }
  void setSRetReturnReg(Register Reg) { SRetReturnReg = Reg; }
  int getSavedHighest() const { return SavedHighest; }
  Register getFDPICReg() const { return FDPICReg; }
  void setFDPICReg(Register Reg) { FDPICReg = Reg; }
  void setSavedHighest(int N) { SavedHighest = N; }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33MACHINEFUNCTIONINFO_H
