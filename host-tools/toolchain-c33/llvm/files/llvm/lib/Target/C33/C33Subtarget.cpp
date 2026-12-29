//===-- C33Subtarget.cpp - C33 subtarget information ----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33Subtarget.h"
#include "C33SelectionDAGInfo.h"

using namespace llvm;

#define DEBUG_TYPE "c33-subtarget"

#define GET_SUBTARGETINFO_TARGET_DESC
#define GET_SUBTARGETINFO_CTOR
#include "C33GenSubtargetInfo.inc"

C33Subtarget &C33Subtarget::initializeSubtargetDependencies(StringRef CPU,
                                                            StringRef FS) {
  CPU = C33_MC::selectCPU(getTargetTriple(), CPU);
  ParseSubtargetFeatures(CPU, /*TuneCPU=*/CPU, FS);
  return *this;
}

C33Subtarget::C33Subtarget(const Triple &TT, StringRef CPU, StringRef FS,
                           const TargetMachine &TM)
    : C33GenSubtargetInfo(TT, CPU, /*TuneCPU=*/CPU, FS),
      InstrInfo(initializeSubtargetDependencies(CPU, FS)), FrameLowering(),
      TLInfo(TM, *this), TSInfo(std::make_unique<C33SelectionDAGInfo>()) {}

C33Subtarget::~C33Subtarget() = default;
