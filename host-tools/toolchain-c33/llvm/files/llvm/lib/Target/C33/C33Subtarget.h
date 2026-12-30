//===-- C33Subtarget.h - C33 subtarget information --------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33SUBTARGET_H
#define LLVM_LIB_TARGET_C33_C33SUBTARGET_H

#include "C33FrameLowering.h"
#include "C33ISelLowering.h"
#include "C33InstrInfo.h"
#include "C33RegisterInfo.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/CodeGen/SelectionDAGTargetInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include <memory>

#define GET_SUBTARGETINFO_HEADER
#include "C33GenSubtargetInfo.inc"

namespace llvm {

class C33Subtarget : public C33GenSubtargetInfo {
  bool IsPE = false;
  bool HasMMU = false;
  bool HasVector = false;
  bool UseLongCalls = false;

  C33InstrInfo InstrInfo;
  C33FrameLowering FrameLowering;
  C33TargetLowering TLInfo;
  std::unique_ptr<const SelectionDAGTargetInfo> TSInfo;

  C33Subtarget &initializeSubtargetDependencies(StringRef CPU, StringRef FS);

public:
  C33Subtarget(const Triple &TT, StringRef CPU, StringRef FS,
               const TargetMachine &TM);
  ~C33Subtarget() override;

  void ParseSubtargetFeatures(StringRef CPU, StringRef TuneCPU, StringRef FS);

  bool isPE() const { return IsPE; }
  bool useLongCalls() const { return UseLongCalls; }
  bool hasMMU() const { return HasMMU; }
  bool hasVector() const { return HasVector; }
  // Linux userland without an MMU: FDPIC, data and addresses through %r15
  // (gcc/ABI.md).
  bool isFDPIC() const {
    return getTargetTriple().isOSLinux() && !getTargetTriple().isC33MMU();
  }
  // Linux userland with an MMU: position-independent ELF modules, whose
  // functions compute the address of __dp themselves (gcc/ABI.md, "C33 Linux
  // ELF").
  bool isLinuxELF() const {
    return getTargetTriple().isOSLinux() && getTargetTriple().isC33MMU();
  }

  const C33InstrInfo *getInstrInfo() const override { return &InstrInfo; }
  const C33FrameLowering *getFrameLowering() const override {
    return &FrameLowering;
  }
  const C33RegisterInfo *getRegisterInfo() const override {
    return &InstrInfo.getRegisterInfo();
  }
  const C33TargetLowering *getTargetLowering() const override {
    return &TLInfo;
  }
  const SelectionDAGTargetInfo *getSelectionDAGInfo() const override {
    return TSInfo.get();
  }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33SUBTARGET_H
