//===-- C33FrameLowering.cpp - C33 frame lowering -------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The frame of host-tools/toolchain-c33/gcc/ABI.md:
//
//   caller's %sp ->  stack arguments
//                    return address        (pushed by call)
//                    %rN ... %r0           (pushn %rN, %r0 lowest)
//                    %r15                  (push, in C33 Linux ELF)
//                    locals, spills
//   %sp, %r3 ->      outgoing arguments
//
// The callee-saved registers %r0-%r3 are saved as one block from %r0 up to
// the highest one used.  The frame pointer, when there is one, is %r3 and
// points where %sp does after the prologue, so frame offsets are positive
// from either.  add/sub %sp,imm10 count words and reach 4092 bytes; a bigger
// frame goes through %r13, which is call-clobbered and never an argument.
//
// In C33 Linux ELF a function that calls another module, or through a pointer,
// saves %r15: the caller can be a function of this module that uses it again.
//
//===----------------------------------------------------------------------===//

#include "C33FrameLowering.h"
#include "C33InstrInfo.h"
#include "C33MachineFunctionInfo.h"
#include "C33Subtarget.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/RegisterScavenging.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineModuleInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/MC/MCDwarf.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"

using namespace llvm;

bool C33FrameLowering::hasFPImpl(const MachineFunction &MF) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  return MF.getTarget().Options.DisableFramePointerElim(MF) ||
         MFI.hasVarSizedObjects() || MFI.isFrameAddressTaken();
}

bool C33FrameLowering::hasReservedCallFrame(const MachineFunction &MF) const {
  return !MF.getFrameInfo().hasVarSizedObjects();
}

static void buildCFI(MachineBasicBlock &MBB, MachineBasicBlock::iterator MBBI,
                     const DebugLoc &DL, const MCCFIInstruction &CFI,
                     MachineInstr::MIFlag Flag) {
  MachineFunction &MF = *MBB.getParent();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  BuildMI(MBB, MBBI, DL, TII.get(TargetOpcode::CFI_INSTRUCTION))
      .addCFIIndex(MF.addFrameInst(CFI))
      .setMIFlag(Flag);
}

// %sp += Amount.
static void adjustSP(MachineBasicBlock &MBB, MachineBasicBlock::iterator MBBI,
                     const DebugLoc &DL, int64_t Amount,
                     MachineInstr::MIFlag Flag) {
  if (Amount == 0)
    return;
  const TargetInstrInfo &TII = *MBB.getParent()->getSubtarget().getInstrInfo();
  uint64_t Mag = Amount < 0 ? -Amount : Amount;
  assert(Mag % 4 == 0 && "the stack pointer moves in words");
  if (Mag <= 1023 * 4) {
    BuildMI(MBB, MBBI, DL, TII.get(Amount < 0 ? C33::SUBSP : C33::ADDSP))
        .addReg(C33::SP)
        .addImm(Mag / 4)
        .setMIFlag(Flag);
    return;
  }
  BuildMI(MBB, MBBI, DL, TII.get(C33::LDsr), C33::R13)
      .addReg(C33::SP)
      .setMIFlag(Flag);
  BuildMI(MBB, MBBI, DL, TII.get(Amount < 0 ? C33::SUBrx : C33::ADDrx),
          C33::R13)
      .addReg(C33::R13)
      .addImm(Mag)
      .setMIFlag(Flag);
  BuildMI(MBB, MBBI, DL, TII.get(C33::STsr), C33::SP)
      .addReg(C33::R13, RegState::Kill)
      .setMIFlag(Flag);
}

void C33FrameLowering::emitPrologue(MachineFunction &MF,
                                    MachineBasicBlock &MBB) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  const C33MachineFunctionInfo *FI = MF.getInfo<C33MachineFunctionInfo>();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  const MCRegisterInfo *MRI = MF.getContext().getRegisterInfo();
  bool NeedsCFI = MF.needsFrameMoves();

  MachineBasicBlock::iterator MBBI = MBB.begin();
  DebugLoc DL = MBBI != MBB.end() ? MBBI->getDebugLoc() : DebugLoc();

  // Step over the pushn spillCalleeSavedRegisters put first.
  int N = FI->getSavedHighest();
  unsigned SaveSize = FI->getSaveSize();
  if (N >= 0) {
    assert(MBBI != MBB.end() && MBBI->getOpcode() == C33::PUSHN);
    ++MBBI;
    if (NeedsCFI) {
      buildCFI(MBB, MBBI, DL,
               MCCFIInstruction::cfiDefCfaOffset(nullptr, 4 + 4 * (N + 1)),
               MachineInstr::FrameSetup);
      for (int I = 0; I <= N; ++I) {
        unsigned Reg = MRI->getDwarfRegNum(C33::R0 + I, true);
        buildCFI(MBB, MBBI, DL,
                 MCCFIInstruction::createOffset(nullptr, Reg,
                                                -4 * (N + 2 - I)),
                 MachineInstr::FrameSetup);
      }
    }
  }

  if (FI->getSavesR15()) {
    assert(MBBI != MBB.end() && MBBI->getOpcode() == C33::PUSH);
    ++MBBI;
    if (NeedsCFI) {
      buildCFI(MBB, MBBI, DL,
               MCCFIInstruction::cfiDefCfaOffset(nullptr, 4 + SaveSize),
               MachineInstr::FrameSetup);
      buildCFI(MBB, MBBI, DL,
               MCCFIInstruction::createOffset(
                   nullptr, MRI->getDwarfRegNum(C33::R15, true),
                   -4 - int(SaveSize)),
               MachineInstr::FrameSetup);
    }
  }

  uint64_t StackSize = MFI.getStackSize();
  assert(StackSize >= SaveSize && "the saved registers are in the frame");
  uint64_t NumBytes = StackSize - SaveSize;
  adjustSP(MBB, MBBI, DL, -int64_t(NumBytes), MachineInstr::FrameSetup);
  if (NumBytes && NeedsCFI)
    buildCFI(MBB, MBBI, DL,
             MCCFIInstruction::cfiDefCfaOffset(nullptr, 4 + StackSize),
             MachineInstr::FrameSetup);

  if (hasFP(MF)) {
    BuildMI(MBB, MBBI, DL, TII.get(C33::LDsr), C33::R3)
        .addReg(C33::SP)
        .setMIFlag(MachineInstr::FrameSetup);
    if (NeedsCFI)
      buildCFI(MBB, MBBI, DL,
               MCCFIInstruction::createDefCfaRegister(
                   nullptr, MRI->getDwarfRegNum(C33::R3, true)),
               MachineInstr::FrameSetup);
  }
}

void C33FrameLowering::emitEpilogue(MachineFunction &MF,
                                    MachineBasicBlock &MBB) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  const C33MachineFunctionInfo *FI = MF.getInfo<C33MachineFunctionInfo>();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();

  MachineBasicBlock::iterator MBBI = MBB.getFirstTerminator();
  DebugLoc DL = MBBI != MBB.end() ? MBBI->getDebugLoc() : DebugLoc();

  // The SP adjustment goes before the popn restoreCalleeSavedRegisters put
  // before the return.
  while (MBBI != MBB.begin()) {
    MachineBasicBlock::iterator Prev = std::prev(MBBI);
    if (Prev->getOpcode() != C33::POPN &&
        !(Prev->getOpcode() == C33::POP &&
          Prev->getOperand(0).getReg() == C33::R15))
      break;
    MBBI = Prev;
  }

  uint64_t NumBytes = MFI.getStackSize() - FI->getSaveSize();

  if (hasFP(MF)) {
    // Dynamic allocations moved %sp; the frame pointer did not move.
    BuildMI(MBB, MBBI, DL, TII.get(C33::STsr), C33::SP)
        .addReg(C33::R3)
        .setMIFlag(MachineInstr::FrameDestroy);
  }
  adjustSP(MBB, MBBI, DL, NumBytes, MachineInstr::FrameDestroy);
}

MachineBasicBlock::iterator C33FrameLowering::eliminateCallFramePseudoInstr(
    MachineFunction &MF, MachineBasicBlock &MBB,
    MachineBasicBlock::iterator I) const {
  if (!hasReservedCallFrame(MF)) {
    int64_t Amount = I->getOperand(0).getImm();
    if (Amount) {
      Amount = alignTo(Amount, getStackAlign());
      adjustSP(MBB, I, I->getDebugLoc(),
               I->getOpcode() == C33::ADJCALLSTACKDOWN ? -Amount : Amount,
               MachineInstr::NoFlags);
    }
  }
  return MBB.erase(I);
}

void C33FrameLowering::determineCalleeSaves(MachineFunction &MF,
                                            BitVector &SavedRegs,
                                            RegScavenger *RS) const {
  TargetFrameLowering::determineCalleeSaves(MF, SavedRegs, RS);
  if (hasFP(MF))
    SavedRegs.set(C33::R3);
  // pushn saves %r0 up to the register it names.
  int N = -1;
  for (int I = 3; I >= 0; --I)
    if (SavedRegs.test(C33::R0 + I)) {
      N = I;
      break;
    }
  for (int I = 0; I <= N; ++I)
    SavedRegs.set(C33::R0 + I);
}

// Two words for the registers that the address of a distant vector spill takes
// (C33RegisterInfo::eliminateFrameIndex).
void C33FrameLowering::processFunctionBeforeFrameFinalized(
    MachineFunction &MF, RegScavenger *RS) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  if (!RS || !MF.getSubtarget<C33Subtarget>().hasMMU() ||
      MFI.estimateStackSize(MF) < 1900)
    return;
  for (int I = 0; I != 2; ++I)
    RS->addScavengingFrameIndex(MFI.CreateSpillStackObject(4, Align(4)));
}

// pushn %rN puts %rN just below the return address and %r0 lowest, so a
// register's slot depends on the highest one saved.
bool C33FrameLowering::assignCalleeSavedSpillSlots(
    MachineFunction &MF, const TargetRegisterInfo *TRI,
    std::vector<CalleeSavedInfo> &CSI) const {
  MachineFrameInfo &MFI = MF.getFrameInfo();
  int N = -1;
  bool SavesR15 = false;
  for (const CalleeSavedInfo &I : CSI) {
    if (I.getReg() == C33::R15)
      SavesR15 = true;
    else if (C33::GPRRegClass.contains(I.getReg()))
      N = std::max<int>(N, I.getReg() - C33::R0);
  }
  auto *FI = MF.getInfo<C33MachineFunctionInfo>();
  FI->setSavedHighest(N);
  FI->setSavesR15(SavesR15);
  // The CFA is aligned to 16. Place whole vector registers on cache
  // line boundaries below the return address and integer save block.
  int VectorOffset = -int(alignTo(4 + FI->getSaveSize(), 16));
  for (CalleeSavedInfo &I : CSI) {
    if (C33::VRRegClass.contains(I.getReg())) {
      VectorOffset -= 16;
      I.setFrameIdx(MFI.CreateFixedSpillStackObject(16, VectorOffset));
      continue;
    }
    if (I.getReg() == C33::R15) {
      I.setFrameIdx(
          MFI.CreateFixedSpillStackObject(4, -4 - int(FI->getSaveSize())));
      continue;
    }
    int R = I.getReg() - C33::R0;
    I.setFrameIdx(MFI.CreateFixedSpillStackObject(4, -4 * (N + 2 - R)));
  }
  return true;
}

bool C33FrameLowering::spillCalleeSavedRegisters(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI,
    ArrayRef<CalleeSavedInfo> CSI, const TargetRegisterInfo *TRI) const {
  if (CSI.empty())
    return true;
  MachineFunction &MF = *MBB.getParent();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  const auto *FI = MF.getInfo<C33MachineFunctionInfo>();
  int N = FI->getSavedHighest();
  assert(N <= 3 && "pushn saves %r0-%r3");
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();

  if (N >= 0) {
    MachineInstrBuilder MIB = BuildMI(MBB, MI, DL, TII.get(C33::PUSHN))
                                  .addReg(C33::R0 + N, RegState::Kill)
                                  .setMIFlag(MachineInstr::FrameSetup);
    for (int I = 0; I <= N; ++I) {
      MBB.addLiveIn(C33::R0 + I);
      if (I != N)
        MIB.addReg(C33::R0 + I, RegState::Implicit | RegState::Kill);
    }
  }
  if (FI->getSavesR15()) {
    MBB.addLiveIn(C33::R15);
    BuildMI(MBB, MI, DL, TII.get(C33::PUSH))
        .addReg(C33::R15)
        .setMIFlag(MachineInstr::FrameSetup);
  }
  // emitPrologue allocates the rest of the frame before these stores.
  for (const CalleeSavedInfo &I : CSI) {
    Register Reg = I.getReg();
    if (!C33::VRRegClass.contains(Reg))
      continue;
    MBB.addLiveIn(Reg);
    TII.storeRegToStackSlot(MBB, MI, Reg, true, I.getFrameIdx(),
                            &C33::VRRegClass, Register(), MachineInstr::FrameSetup);
    if (MF.needsFrameMoves())
      buildCFI(MBB, MI, DL,
               MCCFIInstruction::createOffset(
                   nullptr, TRI->getDwarfRegNum(Reg, true),
                   MF.getFrameInfo().getObjectOffset(I.getFrameIdx())),
               MachineInstr::FrameSetup);
  }
  return true;
}

bool C33FrameLowering::restoreCalleeSavedRegisters(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI,
    MutableArrayRef<CalleeSavedInfo> CSI, const TargetRegisterInfo *TRI) const {
  if (CSI.empty())
    return true;
  MachineFunction &MF = *MBB.getParent();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  const auto *FI = MF.getInfo<C33MachineFunctionInfo>();
  int N = FI->getSavedHighest();
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();

  // The frame pointer (when present) is still live here, including
  // after a dynamic alloca. The integer pops follow the SP adjustment.
  for (const CalleeSavedInfo &I : CSI)
    if (C33::VRRegClass.contains(I.getReg()))
      TII.loadRegFromStackSlot(MBB, MI, I.getReg(), I.getFrameIdx(),
                               &C33::VRRegClass, Register(), 0,
                               MachineInstr::FrameDestroy);
  if (FI->getSavesR15())
    BuildMI(MBB, MI, DL, TII.get(C33::POP), C33::R15)
        .setMIFlag(MachineInstr::FrameDestroy);
  if (N < 0)
    return true;
  MachineInstrBuilder MIB = BuildMI(MBB, MI, DL, TII.get(C33::POPN))
                                .addReg(C33::R0 + N, RegState::Undef)
                                .setMIFlag(MachineInstr::FrameDestroy);
  for (int I = 0; I <= N; ++I)
    MIB.addReg(C33::R0 + I, RegState::ImplicitDefine);
  return true;
}
