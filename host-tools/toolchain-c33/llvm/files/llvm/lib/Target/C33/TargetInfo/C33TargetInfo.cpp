//===-- C33TargetInfo.cpp - C33 target implementation ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "TargetInfo/C33TargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

Target &llvm::getTheC33Target() {
  static Target TheC33Target;
  return TheC33Target;
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC33TargetInfo() {
  RegisterTarget<Triple::c33> X(getTheC33Target(), "c33", "Seiko Epson S1C33",
                                "C33");
}
