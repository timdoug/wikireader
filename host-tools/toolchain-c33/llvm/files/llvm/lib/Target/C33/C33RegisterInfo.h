//===-- C33RegisterInfo.h - C33 register information -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33REGISTERINFO_H
#define LLVM_LIB_TARGET_C33_C33REGISTERINFO_H

#include "llvm/CodeGen/TargetRegisterInfo.h"

#define GET_REGINFO_HEADER
#include "C33GenRegisterInfo.inc"

namespace llvm {

struct C33RegisterInfo : public C33GenRegisterInfo {
  C33RegisterInfo();

  const MCPhysReg *getCalleeSavedRegs(const MachineFunction *MF) const override;
  const uint32_t *getCallPreservedMask(const MachineFunction &MF,
                                       CallingConv::ID CC) const override;
  // C33 Linux ELF: what a function of the calling module preserves, %r15 too.
  const uint32_t *getLocalCallPreservedMask() const;
  BitVector getReservedRegs(const MachineFunction &MF) const override;

  bool eliminateFrameIndex(MachineBasicBlock::iterator II, int SPAdj,
                           unsigned FIOperandNum,
                           RegScavenger *RS = nullptr) const override;

  // The registers of a memory operand of inline assembly.
  const TargetRegisterClass *
  getPointerRegClass(unsigned Kind = 0) const override {
    return &C33::GPRRegClass;
  }

  const TargetRegisterClass *
  getLargestLegalSuperClass(const TargetRegisterClass *RC,
                            const MachineFunction &MF) const override;

  bool shouldCoalesce(MachineInstr *MI, const TargetRegisterClass *SrcRC,
                      unsigned SubReg, const TargetRegisterClass *DstRC,
                      unsigned DstSubReg, const TargetRegisterClass *NewRC,
                      LiveIntervals &LIS) const override;

  Register getFrameRegister(const MachineFunction &MF) const override;

  // For the address of a frame object out of reach of a vector load or store.
  bool requiresRegisterScavenging(const MachineFunction &MF) const override;
  bool requiresFrameIndexScavenging(const MachineFunction &MF) const override {
    return requiresRegisterScavenging(MF);
  }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33REGISTERINFO_H
