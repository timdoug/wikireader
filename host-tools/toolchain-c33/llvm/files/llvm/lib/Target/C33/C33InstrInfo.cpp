//===-- C33InstrInfo.cpp - C33 instruction information --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33InstrInfo.h"
#include "C33Subtarget.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineMemOperand.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Target/TargetMachine.h"

using namespace llvm;

#define GET_INSTRINFO_CTOR_DTOR
#include "C33GenInstrInfo.inc"

C33InstrInfo::C33InstrInfo(const C33Subtarget &STI)
    : C33GenInstrInfo(STI, RI, C33::ADJCALLSTACKDOWN, C33::ADJCALLSTACKUP),
      RI() {}

void C33InstrInfo::copyPhysReg(MachineBasicBlock &MBB,
                               MachineBasicBlock::iterator I,
                               const DebugLoc &DL, Register DestReg,
                               Register SrcReg, bool KillSrc,
                               bool RenamableDest, bool RenamableSrc) const {
  bool DstGPR = C33::GPRRegClass.contains(DestReg);
  bool SrcGPR = C33::GPRRegClass.contains(SrcReg);
  if (DstGPR && SrcGPR) {
    BuildMI(MBB, I, DL, get(C33::MOVrr), DestReg)
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }
  bool DstSingle = C33::FPRRegClass.contains(DestReg);
  bool SrcSingle = C33::FPRRegClass.contains(SrcReg);
  unsigned Move = DstSingle && SrcSingle ? C33::FMOVss
                  : DstSingle && SrcGPR   ? C33::FMOVsr
                  : DstGPR && SrcSingle   ? C33::FMOVrs
                  : C33::DPRRegClass.contains(DestReg, SrcReg) ? C33::FMOVdd
                                                               : 0;
  if (Move) {
    BuildMI(MBB, I, DL, get(Move), DestReg)
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }
  if (C33::GPRPairRegClass.contains(DestReg, SrcReg)) {
    // Two pairs are the same or apart, so either word can go first.
    for (unsigned Sub : {C33::sub_lo, C33::sub_hi})
      BuildMI(MBB, I, DL, get(C33::MOVrr), RI.getSubReg(DestReg, Sub))
          .addReg(RI.getSubReg(SrcReg, Sub), getKillRegState(KillSrc));
    return;
  }
  if (C33::VRRegClass.contains(DestReg, SrcReg)) {
    BuildMI(MBB, I, DL, get(C33::VOR), DestReg)
        .addReg(SrcReg)
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }
  if (DstGPR && C33::SPRRegClass.contains(SrcReg)) {
    BuildMI(MBB, I, DL, get(C33::LDsr), DestReg).addReg(SrcReg);
    return;
  }
  if (SrcGPR && C33::SPRRegClass.contains(DestReg)) {
    BuildMI(MBB, I, DL, get(C33::STsr), DestReg)
        .addReg(SrcReg, getKillRegState(KillSrc));
    return;
  }
  llvm_unreachable("C33: impossible register copy");
}

void C33InstrInfo::storeRegToStackSlot(MachineBasicBlock &MBB,
                                       MachineBasicBlock::iterator MI,
                                       Register SrcReg, bool IsKill,
                                       int FrameIndex,
                                       const TargetRegisterClass *RC,
                                       Register VReg,
                                       MachineInstr::MIFlag Flags) const {
  MachineFunction &MF = *MBB.getParent();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  MachineMemOperand *MMO = MF.getMachineMemOperand(
      MachinePointerInfo::getFixedStack(MF, FrameIndex),
      MachineMemOperand::MOStore, MFI.getObjectSize(FrameIndex),
      MFI.getObjectAlign(FrameIndex));
  BuildMI(MBB, MI, DL,
          get(C33::VRRegClass.hasSubClassEq(RC)        ? C33::VSTQ
              : C33::FPRRegClass.hasSubClassEq(RC)     ? C33::FSTS
              : C33::DPRRegClass.hasSubClassEq(RC)     ? C33::FSTD
              : C33::GPRPairRegClass.hasSubClassEq(RC) ? C33::STPAIR
                                                       : C33::STW))
      .addReg(SrcReg, getKillRegState(IsKill))
      .addFrameIndex(FrameIndex)
      .addImm(0)
      .addMemOperand(MMO)
      .setMIFlag(Flags);
}

void C33InstrInfo::loadRegFromStackSlot(MachineBasicBlock &MBB,
                                        MachineBasicBlock::iterator MI,
                                        Register DestReg, int FrameIndex,
                                        const TargetRegisterClass *RC,
                                        Register VReg, unsigned SubReg,
                                        MachineInstr::MIFlag Flags) const {
  MachineFunction &MF = *MBB.getParent();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  MachineMemOperand *MMO = MF.getMachineMemOperand(
      MachinePointerInfo::getFixedStack(MF, FrameIndex),
      MachineMemOperand::MOLoad, MFI.getObjectSize(FrameIndex),
      MFI.getObjectAlign(FrameIndex));
  BuildMI(MBB, MI, DL,
          get(C33::VRRegClass.hasSubClassEq(RC)        ? C33::VLDQ
              : C33::FPRRegClass.hasSubClassEq(RC)     ? C33::FLDS
              : C33::DPRRegClass.hasSubClassEq(RC)     ? C33::FLDD
              : C33::GPRPairRegClass.hasSubClassEq(RC) ? C33::LDPAIR
                                                       : C33::LDW),
          DestReg)
      .addFrameIndex(FrameIndex)
      .addImm(0)
      .addMemOperand(MMO)
      .setMIFlag(Flags);
}

// The bytes a memory pseudo expands to, once its base is known.
static unsigned memSize(const MachineInstr &MI, unsigned BaseIdx,
                        unsigned AccessSize, unsigned Add = 0) {
  const MachineOperand &Base = MI.getOperand(BaseIdx);
  if (!Base.isReg() || !MI.getOperand(BaseIdx + 1).isImm())
    return 6; // A frame index or a symbol: the largest form.
  int64_t Off = MI.getOperand(BaseIdx + 1).getImm() + Add;
  if (Base.getReg() == C33::SP) {
    if (Off % AccessSize == 0 && Off / AccessSize < 64)
      return 2;
    return isUInt<19>(Off) ? 4 : 6;
  }
  return 2 + 2 * C33::extWordsForDisp(Off);
}

unsigned C33InstrInfo::getInstSizeInBytes(const MachineInstr &MI) const {
  switch (MI.getOpcode()) {
  case TargetOpcode::INLINEASM:
  case TargetOpcode::INLINEASM_BR: {
    const MachineFunction &MF = *MI.getParent()->getParent();
    const char *AsmStr = MI.getOperand(0).getSymbolName();
    return getInlineAsmLength(AsmStr, MF.getTarget().getMCAsmInfo());
  }
  case C33::LI:
    if (MI.getOperand(1).isImm())
      return 2 + 2 * C33::extWordsForImm6(MI.getOperand(1).getImm(), true);
    return 6;
  case C33::GETDP:
    return 10;
  case C33::DPFAR:
    return 8;
  case C33::LDTP:
    return 2;
  case C33::UDIVREM:
    return MI.getOperand(1).isDead() ? 2 : 4;
  case C33::LDPAIR:
  case C33::STPAIR:
    return memSize(MI, 1, 4) + memSize(MI, 1, 4, 4);
  case C33::LLSC_CMP_SWAP32:
    return 10;
  case C33::LLSC_CMP_SWAP64:
    return 14;
  case C33::LLSC_SWAP32:
  case C33::LLSC_SWAP64:
    return 6;
  case C33::LA:
  case C33::LDPOOL:
  case C33::DPADD:
  case C33::POOLADD:
    return 6;
  case C33::ADDrx:
  case C33::SUBrx:
    return 2 + 2 * C33::extWordsForImm6(MI.getOperand(2).getImm(), false);
  case C33::ANDrx:
  case C33::ORrx:
  case C33::XORrx:
    return 2 + 2 * C33::extWordsForImm6(MI.getOperand(2).getImm(), true);
  case C33::CMPrx:
    return 2 + 2 * C33::extWordsForImm6(MI.getOperand(1).getImm(), true);
  case C33::LDB:
  case C33::LDUB:
    return memSize(MI, 1, 1);
  case C33::LDH:
  case C33::LDUH:
    return memSize(MI, 1, 2);
  case C33::LDW:
    return memSize(MI, 1, 4);
  case C33::STB:
    return memSize(MI, 1, 1);
  case C33::STH:
    return memSize(MI, 1, 2);
  case C33::STW:
    return memSize(MI, 1, 4);
  case C33::FRAMEADDR:
    return 8;
  case C33::Bcc:
    return 4;
  case C33::CALLsym:
  case C33::TAILJMP:
    return 6;
  case C33::TAILJMPr:
    return 2;
  case C33::MUL:
  case C33::MULHS:
  case C33::MULHU:
    return 4;
  case C33::MULLHS:
  case C33::MULLHU:
    return 6;
  case C33::ATOMIC_CMP_SWAP32:
    return 14;
  case C33::ATOMIC_SWAP32:
    return 10;
  case C33::ATOMIC_LOAD64:
    return 12;
  case C33::ATOMIC_SWAP64:
    return 18;
  case C33::ATOMIC_CMP_SWAP64:
    return 26;
  default:
    return get(MI.getOpcode()).getSize();
  }
}

C33::CondCode C33InstrInfo::getOppositeCondition(C33::CondCode CC) {
  switch (CC) {
  case C33::COND_GT:  return C33::COND_LE;
  case C33::COND_GE:  return C33::COND_LT;
  case C33::COND_LT:  return C33::COND_GE;
  case C33::COND_LE:  return C33::COND_GT;
  case C33::COND_UGT: return C33::COND_ULE;
  case C33::COND_UGE: return C33::COND_ULT;
  case C33::COND_ULT: return C33::COND_UGE;
  case C33::COND_ULE: return C33::COND_UGT;
  case C33::COND_EQ:  return C33::COND_NE;
  case C33::COND_NE:  return C33::COND_EQ;
  default:
    llvm_unreachable("invalid condition");
  }
}

bool C33InstrInfo::reverseBranchCondition(
    SmallVectorImpl<MachineOperand> &Cond) const {
  assert(Cond.size() == 1 && "invalid branch condition");
  Cond[0].setImm(getOppositeCondition(C33::CondCode(Cond[0].getImm())));
  return false;
}

bool C33InstrInfo::analyzeBranch(MachineBasicBlock &MBB,
                                 MachineBasicBlock *&TBB,
                                 MachineBasicBlock *&FBB,
                                 SmallVectorImpl<MachineOperand> &Cond,
                                 bool AllowModify) const {
  MachineBasicBlock::iterator I = MBB.end();
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (!isUnpredicatedTerminator(*I))
      break;
    if (!I->isBranch())
      return true;

    if (I->getOpcode() == C33::JP) {
      if (!AllowModify) {
        TBB = I->getOperand(0).getMBB();
        continue;
      }
      // Everything after an unconditional jump is dead.
      while (std::next(I) != MBB.end())
        std::next(I)->eraseFromParent();
      Cond.clear();
      FBB = nullptr;
      if (MBB.isLayoutSuccessor(I->getOperand(0).getMBB())) {
        TBB = nullptr;
        I->eraseFromParent();
        I = MBB.end();
        continue;
      }
      TBB = I->getOperand(0).getMBB();
      continue;
    }

    if (I->getOpcode() != C33::Bcc)
      return true;

    if (Cond.empty()) {
      FBB = TBB;
      TBB = I->getOperand(0).getMBB();
      Cond.push_back(MachineOperand::CreateImm(I->getOperand(1).getImm()));
      continue;
    }
    // Two conditional branches: leave them alone.
    return true;
  }
  return false;
}

unsigned C33InstrInfo::removeBranch(MachineBasicBlock &MBB,
                                    int *BytesRemoved) const {
  MachineBasicBlock::iterator I = MBB.end();
  unsigned Count = 0;
  int Bytes = 0;
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (I->getOpcode() != C33::JP && I->getOpcode() != C33::Bcc)
      break;
    Bytes += getInstSizeInBytes(*I);
    I->eraseFromParent();
    I = MBB.end();
    ++Count;
  }
  if (BytesRemoved)
    *BytesRemoved = Bytes;
  return Count;
}

unsigned C33InstrInfo::insertBranch(MachineBasicBlock &MBB,
                                    MachineBasicBlock *TBB,
                                    MachineBasicBlock *FBB,
                                    ArrayRef<MachineOperand> Cond,
                                    const DebugLoc &DL, int *BytesAdded) const {
  assert(TBB && "insertBranch must not be told to insert a fallthrough");
  assert((Cond.size() == 1 || Cond.empty()) && "invalid branch condition");
  int Bytes = 0;
  unsigned Count;
  if (Cond.empty()) {
    MachineInstr &MI = *BuildMI(&MBB, DL, get(C33::JP)).addMBB(TBB);
    Bytes += getInstSizeInBytes(MI);
    Count = 1;
  } else {
    MachineInstr &MI =
        *BuildMI(&MBB, DL, get(C33::Bcc)).addMBB(TBB).addImm(Cond[0].getImm());
    Bytes += getInstSizeInBytes(MI);
    Count = 1;
    if (FBB) {
      MachineInstr &J = *BuildMI(&MBB, DL, get(C33::JP)).addMBB(FBB);
      Bytes += getInstSizeInBytes(J);
      ++Count;
    }
  }
  if (BytesAdded)
    *BytesAdded = Bytes;
  return Count;
}

// cmp %rX,0.
bool C33InstrInfo::analyzeCompare(const MachineInstr &MI, Register &SrcReg,
                                  Register &SrcReg2, int64_t &CmpMask,
                                  int64_t &CmpValue) const {
  if (MI.getOpcode() != C33::CMPri || !MI.getOperand(1).isImm() ||
      MI.getOperand(1).getImm() != 0)
    return false;
  SrcReg = MI.getOperand(0).getReg();
  SrcReg2 = Register();
  CmpMask = ~0;
  CmpValue = 0;
  return true;
}

// The ALU operations whose Z flag is that of their result.
static bool setsZeroFlag(unsigned Opc) {
  switch (Opc) {
  case C33::ADDrr: case C33::ADDri: case C33::ADDrx:
  case C33::SUBrr: case C33::SUBri: case C33::SUBrx:
  case C33::ANDrr: case C33::ANDri: case C33::ANDrx:
  case C33::ORrr:  case C33::ORri:  case C33::ORrx:
  case C33::XORrr: case C33::XORri: case C33::XORrx:
  case C33::NOTrr:
  case C33::SLLrr: case C33::SLLri: case C33::SLLrihi:
  case C33::SRLrr: case C33::SRLri: case C33::SRLrihi:
  case C33::SRArr: case C33::SRAri: case C33::SRArihi:
    return true;
  default:
    return false;
  }
}

// Drop cmp %rX,0 when the instruction that computed %rX, earlier in the
// block, already set Z from it and only eq/ne branches read the flags.
// add and sub set V and C as cmp would not, so other conditions keep the
// compare.
bool C33InstrInfo::optimizeCompareInstr(MachineInstr &CmpInstr, Register SrcReg,
                                        Register SrcReg2, int64_t CmpMask,
                                        int64_t CmpValue,
                                        const MachineRegisterInfo *MRI) const {
  if (CmpValue != 0 || !SrcReg.isVirtual())
    return false;
  MachineInstr *Def = MRI->getUniqueVRegDef(SrcReg);
  if (!Def || Def->getParent() != CmpInstr.getParent() ||
      !setsZeroFlag(Def->getOpcode()))
    return false;
  int PSRDef = Def->findRegisterDefOperandIdx(C33::PSR, /*TRI=*/nullptr);
  if (PSRDef < 0)
    return false;
  // Nothing between the two may touch the flags.
  for (MachineBasicBlock::iterator I = std::next(Def->getIterator()),
                                   E = CmpInstr.getIterator();
       I != E; ++I)
    if (I->readsRegister(C33::PSR, nullptr) ||
        I->modifiesRegister(C33::PSR, nullptr))
      return false;
  // Every reader after the compare, up to the next writer, is an eq/ne Bcc,
  // and the flags are dead past the block.
  bool Redefined = false;
  for (MachineBasicBlock::iterator I = std::next(CmpInstr.getIterator()),
                                   E = CmpInstr.getParent()->end();
       I != E; ++I) {
    if (I->readsRegister(C33::PSR, nullptr)) {
      if (I->getOpcode() != C33::Bcc)
        return false;
      int64_t CC = I->getOperand(1).getImm();
      if (CC != C33::COND_EQ && CC != C33::COND_NE)
        return false;
    }
    if (I->modifiesRegister(C33::PSR, nullptr)) {
      Redefined = true;
      break;
    }
  }
  if (!Redefined)
    for (MachineBasicBlock *Succ : CmpInstr.getParent()->successors())
      if (Succ->isLiveIn(C33::PSR))
        return false;
  Def->getOperand(PSRDef).setIsDead(false);
  CmpInstr.eraseFromParent();
  return true;
}
