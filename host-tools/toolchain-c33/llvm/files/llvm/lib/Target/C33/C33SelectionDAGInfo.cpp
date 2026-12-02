//===-- C33SelectionDAGInfo.cpp - C33 SelectionDAG info -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33SelectionDAGInfo.h"

#define GET_SDNODE_DESC
#include "C33GenSDNodeInfo.inc"

using namespace llvm;

C33SelectionDAGInfo::C33SelectionDAGInfo()
    : SelectionDAGGenTargetInfo(C33GenSDNodeInfo) {}

C33SelectionDAGInfo::~C33SelectionDAGInfo() = default;
