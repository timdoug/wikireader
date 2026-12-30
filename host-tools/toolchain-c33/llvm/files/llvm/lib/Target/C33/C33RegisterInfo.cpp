//===-- C33RegisterInfo.cpp - C33 register information --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33RegisterInfo.h"
#include "C33FrameLowering.h"
#include "C33Subtarget.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define GET_REGINFO_TARGET_DESC
#include "C33GenRegisterInfo.inc"

C33RegisterInfo::C33RegisterInfo() : C33GenRegisterInfo(C33::PC) {}

const MCPhysReg *
C33RegisterInfo::getCalleeSavedRegs(const MachineFunction *MF) const {
  // %r15 is saved by a function with a call that can change it, by the
  // register mask of the call.
  return MF->getSubtarget<C33Subtarget>().isLinuxELF() ? CSR_C33_DP_SaveList
                                                       : CSR_C33_SaveList;
}

const uint32_t *C33RegisterInfo::getLocalCallPreservedMask() const {
  return CSR_C33_DP_RegMask;
}

const uint32_t *C33RegisterInfo::getCallPreservedMask(const MachineFunction &MF,
                                                      CallingConv::ID) const {
  return CSR_C33_RegMask;
}

BitVector C33RegisterInfo::getReservedRegs(const MachineFunction &MF) const {
  BitVector Reserved(getNumRegs());
  // %r15 is the data area pointer, which -medda32 code leaves alone too.
  for (MCPhysReg R : {C33::R15, C33::SP, C33::PSR, C33::ALR, C33::AHR,
                      C33::LCO, C33::LSA, C33::LEA, C33::SOR, C33::TTBR,
                      C33::DP, C33::IDIR, C33::DBBR, C33::USP, C33::SSP,
                      C33::PC, C33::PTBR, C33::FAR, C33::FSR, C33::MMUCR,
                      C33::TP, C33::CPUID})
    Reserved.set(R);
  Reserved.set(C33::D14);
  if (MF.getSubtarget().getFrameLowering()->hasFP(MF)) {
    Reserved.set(C33::R3);
    Reserved.set(C33::D2);
  }
  return Reserved;
}

// Some operands of extended instructions have two registers to be in. A copy
// next to the instruction keeps that constraint off the rest of the live
// range, where it could leave the allocator without a register; the
// allocation hint of the copy removes it when the registers allow.
bool C33RegisterInfo::shouldCoalesce(
    MachineInstr *MI, const TargetRegisterClass *SrcRC, unsigned SubReg,
    const TargetRegisterClass *DstRC, unsigned DstSubReg,
    const TargetRegisterClass *NewRC, LiveIntervals &LIS) const {
  return NewRC->getNumRegs() > 2 ||
         (SrcRC->getNumRegs() <= 2 && DstRC->getNumRegs() <= 2);
}

// The allocator widens the class of a part that it splits off a live range to
// this class when the instructions in the part permit it. Otherwise a value
// from one of the classes with two registers stays in those two, which can
// both be the arguments of a call.
const TargetRegisterClass *C33RegisterInfo::getLargestLegalSuperClass(
    const TargetRegisterClass *RC, const MachineFunction &MF) const {
  return C33::GPRRegClass.hasSubClassEq(RC) ? &C33::GPRRegClass : RC;
}

Register C33RegisterInfo::getFrameRegister(const MachineFunction &MF) const {
  return MF.getSubtarget().getFrameLowering()->hasFP(MF) ? C33::R3 : C33::SP;
}

bool C33RegisterInfo::requiresRegisterScavenging(
    const MachineFunction &MF) const {
  return MF.getSubtarget<C33Subtarget>().hasMMU();
}

// Does a displacement fit the instruction? Only the vector loads and stores
// have a limit: 13 signed bits after %sp, and 12 after a general register.
static bool frameOffsetFits(unsigned Opcode, Register Base, int64_t Offset) {
  switch (Opcode) {
  case C33::VLDQ:
  case C33::VSTQ:
    return Base == C33::SP ? isInt<13>(Offset) : isInt<12>(Offset);
  case C33::VLDD:
  case C33::VSTD:
  case C33::VLDW:
  case C33::VSTW:
    return Base != C33::SP && isInt<12>(Offset);
  default:
    return true;
  }
}

// A frame index is the base of a code generator memory pseudo (memri): it
// becomes %sp, or %r3 with a frame pointer, and the offset grows by the
// object's place.  Both point at the bottom of the fixed frame, so every
// offset is positive: the [%rb] and [%sp+imm] forms encode only those.
bool C33RegisterInfo::eliminateFrameIndex(MachineBasicBlock::iterator II,
                                          int SPAdj, unsigned FIOperandNum,
                                          RegScavenger *RS) const {
  MachineInstr &MI = *II;
  MachineFunction &MF = *MI.getParent()->getParent();
  const TargetFrameLowering *TFI = MF.getSubtarget().getFrameLowering();
  int FI = MI.getOperand(FIOperandNum).getIndex();

  Register FrameReg;
  int64_t Offset = TFI->getFrameIndexReference(MF, FI, FrameReg).getFixed();
  if (FrameReg == C33::SP)
    Offset += SPAdj;
  Offset += MI.getOperand(FIOperandNum + 1).getImm();
  if (Offset < 0)
    report_fatal_error("C33: negative frame offset");

  if (!frameOffsetFits(MI.getOpcode(), FrameReg, Offset)) {
    // The address goes in a register of the scavenger. The addition changes
    // the flags, which are saved when they are live.
    MachineBasicBlock &MBB = *MI.getParent();
    const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
    MachineRegisterInfo &MRI = MF.getRegInfo();
    const DebugLoc &DL = MI.getDebugLoc();
    Register Flags;
    if (MBB.computeRegisterLiveness(this, C33::PSR, II, 100) !=
        MachineBasicBlock::LQR_Dead) {
      Flags = MRI.createVirtualRegister(&C33::GPRRegClass);
      BuildMI(MBB, II, DL, TII.get(C33::LDsr), Flags).addReg(C33::PSR);
    }
    Register Addr = MRI.createVirtualRegister(&C33::GPRRegClass);
    BuildMI(MBB, II, DL, TII.get(C33::FRAMEADDR), Addr)
        .addReg(FrameReg)
        .addImm(Offset);
    if (Flags)
      BuildMI(MBB, II, DL, TII.get(C33::STsr), C33::PSR)
          .addReg(Flags, RegState::Kill);
    MI.getOperand(FIOperandNum).ChangeToRegister(Addr, false, false, true);
    MI.getOperand(FIOperandNum + 1).ChangeToImmediate(0);
    return false;
  }

  MI.getOperand(FIOperandNum).ChangeToRegister(FrameReg, false);
  MI.getOperand(FIOperandNum + 1).ChangeToImmediate(Offset);
  return false;
}
