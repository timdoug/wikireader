//===-- C33SelectionDAGInfo.h - C33 SelectionDAG info -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_C33SELECTIONDAGINFO_H
#define LLVM_LIB_TARGET_C33_C33SELECTIONDAGINFO_H

#include "llvm/CodeGen/SelectionDAGTargetInfo.h"

#define GET_SDNODE_ENUM
#include "C33GenSDNodeInfo.inc"

namespace llvm {

class C33SelectionDAGInfo : public SelectionDAGGenTargetInfo {
public:
  C33SelectionDAGInfo();
  ~C33SelectionDAGInfo() override;
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_C33SELECTIONDAGINFO_H
