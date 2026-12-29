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
  // C33 Linux ELF: is %r15 saved, below those?
  bool SavesR15 = false;
  // The data pointer: in FDPIC the copy of %r15 taken at entry; in C33 Linux
  // ELF the address of __dp, computed at entry when something uses it.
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
  bool getSavesR15() const { return SavesR15; }
  void setSavesR15(bool S) { SavesR15 = S; }
  // The bytes pushn and push store.
  unsigned getSaveSize() const {
    return 4 * (SavedHighest + 1) + (SavesR15 ? 4 : 0);
  }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33MACHINEFUNCTIONINFO_H
