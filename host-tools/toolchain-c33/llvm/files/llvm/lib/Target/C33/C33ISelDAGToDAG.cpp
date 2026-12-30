//===-- C33ISelDAGToDAG.cpp - C33 instruction selector --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33.h"
#include "C33SelectionDAGInfo.h"
#include "C33Subtarget.h"
#include "C33TargetMachine.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/CodeGen/SelectionDAGISel.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/Support/Debug.h"

using namespace llvm;

#define DEBUG_TYPE "c33-isel"
#define PASS_NAME "C33 DAG->DAG Pattern Instruction Selection"

namespace {

class C33DAGToDAGISel : public SelectionDAGISel {
  const C33Subtarget *Subtarget = nullptr;

public:
  C33DAGToDAGISel() = delete;
  C33DAGToDAGISel(C33TargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISel(TM, OptLevel) {}

  bool runOnMachineFunction(MachineFunction &MF) override {
    Subtarget = &MF.getSubtarget<C33Subtarget>();
    return SelectionDAGISel::runOnMachineFunction(MF);
  }
  void Select(SDNode *N) override;
  bool SelectAddr(SDValue Addr, SDValue &Base, SDValue &Offset);
  bool SelectAddrV(SDValue Addr, SDValue &Base, SDValue &Offset);
  bool foldsDPOffset(SDValue DPAddr, int64_t C) const;
  bool SelectInlineAsmMemoryOperand(const SDValue &Op,
                                    InlineAsm::ConstraintCode ConstraintID,
                                    std::vector<SDValue> &OutOps) override;

#include "C33GenDAGISel.inc"
};

class C33DAGToDAGISelLegacy : public SelectionDAGISelLegacy {
public:
  static char ID;
  C33DAGToDAGISelLegacy(C33TargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISelLegacy(
            ID, std::make_unique<C33DAGToDAGISel>(TM, OptLevel)) {}
};

} // namespace

char C33DAGToDAGISelLegacy::ID = 0;

INITIALIZE_PASS(C33DAGToDAGISelLegacy, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createC33ISelDag(C33TargetMachine &TM,
                                     CodeGenOptLevel OptLevel) {
  return new C33DAGToDAGISelLegacy(TM, OptLevel);
}

// Can an offset join that of the symbol in doff_hi and doff_lo? In C33 Linux ELF,
// only while the sum stays in the object: a sum below __dp is out of range.
bool C33DAGToDAGISel::foldsDPOffset(SDValue DPAddr, int64_t C) const {
  if (!C || !Subtarget->isLinuxELF())
    return true;
  auto *G = cast<GlobalAddressSDNode>(DPAddr.getOperand(1));
  auto *Var = dyn_cast<GlobalVariable>(G->getGlobal());
  int64_t Sum = G->getOffset() + C;
  return Var && Sum >= 0 &&
         uint64_t(Sum) <=
             CurDAG->getDataLayout().getTypeAllocSize(Var->getValueType());
}

// A base and a displacement the ext words can hold: [%rb] takes 0 to 2^26-1,
// and a frame index becomes %sp or %r3 with a positive offset.
bool C33DAGToDAGISel::SelectAddr(SDValue Addr, SDValue &Base,
                                 SDValue &Offset) {
  SDLoc DL(Addr);
  // FDPIC: the module's data, [%dp] with the symbol's offset from __dp in
  // the ext words.
  {
    SDValue A = Addr;
    int64_t C = 0;
    if (CurDAG->isBaseWithConstantOffset(A)) {
      C = cast<ConstantSDNode>(A.getOperand(1))->getSExtValue();
      A = A.getOperand(0);
    }
    if (A.getOpcode() == C33ISD::DPADDR && foldsDPOffset(A, C)) {
      auto *G = cast<GlobalAddressSDNode>(A.getOperand(1));
      Base = A.getOperand(0);
      Offset = CurDAG->getTargetGlobalAddress(G->getGlobal(), DL, MVT::i32,
                                              G->getOffset() + C);
      return true;
    }
  }
  if (auto *FIN = dyn_cast<FrameIndexSDNode>(Addr)) {
    Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i32);
    Offset = CurDAG->getTargetConstant(0, DL, MVT::i32);
    return true;
  }
  if (CurDAG->isBaseWithConstantOffset(Addr)) {
    int64_t C = cast<ConstantSDNode>(Addr.getOperand(1))->getSExtValue();
    if (C >= 0 && isUInt<26>(C)) {
      SDValue B = Addr.getOperand(0);
      if (auto *FIN = dyn_cast<FrameIndexSDNode>(B))
        Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i32);
      else
        Base = B;
      Offset = CurDAG->getTargetConstant(C, DL, MVT::i32);
      return true;
    }
  }
  Base = Addr;
  Offset = CurDAG->getTargetConstant(0, DL, MVT::i32);
  return true;
}

// The address of a vector load or store: a general register and a signed
// 12-bit displacement, or a frame object, whose offset eliminateFrameIndex
// checks.
bool C33DAGToDAGISel::SelectAddrV(SDValue Addr, SDValue &Base,
                                  SDValue &Offset) {
  SDLoc DL(Addr);
  int64_t C = 0;
  Base = Addr;
  if (CurDAG->isBaseWithConstantOffset(Addr)) {
    int64_t D = cast<ConstantSDNode>(Addr.getOperand(1))->getSExtValue();
    if (isInt<12>(D) && (D >= 0 || !isa<FrameIndexSDNode>(Addr.getOperand(0)))) {
      Base = Addr.getOperand(0);
      C = D;
    }
  }
  if (auto *FIN = dyn_cast<FrameIndexSDNode>(Base))
    Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i32);
  Offset = CurDAG->getSignedTargetConstant(C, DL, MVT::i32);
  return true;
}

bool C33DAGToDAGISel::SelectInlineAsmMemoryOperand(
    const SDValue &Op, InlineAsm::ConstraintCode ConstraintID,
    std::vector<SDValue> &OutOps) {
  if (ConstraintID != InlineAsm::ConstraintCode::m)
    return true;
  SDValue Base, Offset;
  SelectAddr(Op, Base, Offset);
  OutOps.push_back(Base);
  OutOps.push_back(Offset);
  return false;
}

void C33DAGToDAGISel::Select(SDNode *N) {
  if (N->isMachineOpcode()) {
    N->setNodeId(-1);
    return;
  }

  SDLoc DL(N);
  auto vectorStep = [&](SDValue Offset) {
    return CurDAG->getSignedTargetConstant(
        cast<ConstantSDNode>(Offset)->getSExtValue(), DL, MVT::i32);
  };
  switch (N->getOpcode()) {
  case ISD::LOAD: {
    // ld.<size> %rd,[%rb]+
    auto *LD = cast<LoadSDNode>(N);
    if (LD->getAddressingMode() != ISD::POST_INC)
      break;
    if (LD->getMemoryVT().isVector()) {
      MachineSDNode *MN = CurDAG->getMachineNode(
          C33::VQLD_RBI, DL, LD->getValueType(0), MVT::i32, MVT::Other,
          {LD->getBasePtr(), vectorStep(LD->getOffset()), LD->getChain()});
      CurDAG->setNodeMemRefs(MN, {LD->getMemOperand()});
      ReplaceNode(N, MN);
      return;
    }
    bool Signed = LD->getExtensionType() == ISD::SEXTLOAD;
    unsigned Opc;
    switch (LD->getMemoryVT().getSimpleVT().SimpleTy) {
    case MVT::i8:
      Opc = Signed ? C33::LDB_RBI : C33::LDUB_RBI;
      break;
    case MVT::i16:
      Opc = Signed ? C33::LDH_RBI : C33::LDUH_RBI;
      break;
    case MVT::i32:
      Opc = C33::LDW_RBI;
      break;
    default:
      llvm_unreachable("unexpected post-increment load");
    }
    MachineSDNode *MN =
        CurDAG->getMachineNode(Opc, DL, MVT::i32, MVT::i32, MVT::Other,
                               LD->getBasePtr(), LD->getChain());
    CurDAG->setNodeMemRefs(MN, {LD->getMemOperand()});
    ReplaceNode(N, MN);
    return;
  }
  case ISD::STORE: {
    // ld.<size> [%rb]+,%rs
    auto *ST = cast<StoreSDNode>(N);
    if (ST->getAddressingMode() != ISD::POST_INC)
      break;
    if (ST->getMemoryVT().isVector()) {
      MachineSDNode *MN = CurDAG->getMachineNode(
          C33::VQST_RBI, DL, MVT::i32, MVT::Other,
          {ST->getValue(), ST->getBasePtr(), vectorStep(ST->getOffset()),
           ST->getChain()});
      CurDAG->setNodeMemRefs(MN, {ST->getMemOperand()});
      ReplaceNode(N, MN);
      return;
    }
    unsigned Opc;
    switch (ST->getMemoryVT().getSimpleVT().SimpleTy) {
    case MVT::i8:
      Opc = C33::STB_RBI;
      break;
    case MVT::i16:
      Opc = C33::STH_RBI;
      break;
    case MVT::i32:
      Opc = C33::STW_RBI;
      break;
    default:
      llvm_unreachable("unexpected post-increment store");
    }
    MachineSDNode *MN = CurDAG->getMachineNode(
        Opc, DL, MVT::i32, MVT::Other, ST->getValue(), ST->getBasePtr(),
        ST->getChain());
    CurDAG->setNodeMemRefs(MN, {ST->getMemOperand()});
    ReplaceNode(N, MN);
    return;
  }
  case C33ISD::BUILD_F64: {
    SDValue Ops[] = {
        CurDAG->getTargetConstant(C33::DPRRegClassID, DL, MVT::i32),
        N->getOperand(0),
        CurDAG->getTargetConstant(C33::sub_lo, DL, MVT::i32),
        N->getOperand(1),
        CurDAG->getTargetConstant(C33::sub_hi, DL, MVT::i32)};
    ReplaceNode(N, CurDAG->getMachineNode(TargetOpcode::REG_SEQUENCE, DL,
                                          MVT::f64, Ops));
    return;
  }
  case C33ISD::SPLIT_F64: {
    SDValue V = N->getOperand(0);
    SDValue Lo = CurDAG->getTargetExtractSubreg(C33::sub_lo, DL, MVT::i32, V);
    SDValue Hi = CurDAG->getTargetExtractSubreg(C33::sub_hi, DL, MVT::i32, V);
    ReplaceUses(SDValue(N, 0), Lo);
    ReplaceUses(SDValue(N, 1), Hi);
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::FrameIndex: {
    int FI = cast<FrameIndexSDNode>(N)->getIndex();
    SDValue TFI = CurDAG->getTargetFrameIndex(FI, MVT::i32);
    CurDAG->SelectNodeTo(N, C33::FRAMEADDR, MVT::i32, TFI,
                         CurDAG->getTargetConstant(0, DL, MVT::i32));
    return;
  }
  case ISD::ADD: {
    // The address of a frame object plus a constant.
    if (auto *FIN = dyn_cast<FrameIndexSDNode>(N->getOperand(0)))
      if (auto *C = dyn_cast<ConstantSDNode>(N->getOperand(1)))
        if (C->getSExtValue() >= 0) {
          SDValue TFI = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i32);
          CurDAG->SelectNodeTo(
              N, C33::FRAMEADDR, MVT::i32, TFI,
              CurDAG->getSignedTargetConstant(C->getSExtValue(), DL, MVT::i32));
          return;
        }
    break;
  }
  default:
    break;
  }

  SelectCode(N);
}
