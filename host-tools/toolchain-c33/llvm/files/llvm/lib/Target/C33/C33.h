//===-- C33.h - Top-level interface for the C33 back end --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33_H
#define LLVM_LIB_TARGET_C33_C33_H

#include "MCTargetDesc/C33BaseInfo.h"
#include "llvm/Support/CodeGen.h"

namespace llvm {
class C33TargetMachine;
class FunctionPass;
class PassRegistry;

FunctionPass *createC33ISelDag(C33TargetMachine &TM, CodeGenOptLevel OptLevel);
FunctionPass *createC33DelaySlotFillerPass();
FunctionPass *createC33SplitNarrowRegsPass();

void initializeC33AsmPrinterPass(PassRegistry &);
void initializeC33DAGToDAGISelLegacyPass(PassRegistry &);
void initializeC33DelaySlotFillerPass(PassRegistry &);
void initializeC33SplitNarrowRegsPass(PassRegistry &);
} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33_H
