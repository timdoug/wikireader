//===-- C33TargetInfo.h - C33 target implementation -------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_TARGETINFO_C33TARGETINFO_H
#define LLVM_LIB_TARGET_C33_TARGETINFO_C33TARGETINFO_H

namespace llvm {
class Target;

Target &getTheC33Target();
} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_TARGETINFO_C33TARGETINFO_H
