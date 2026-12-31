//===-- C33DelaySlotFiller.cpp - Fill C33 delay slots ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A branch, jump, call or return has a .d form whose one delay slot runs the
// next instruction, on either path (gcc/ABI.md, "Delay slots").  This moves
// the instruction before such a branch into its slot when that leaves the
// program's meaning alone:
//
// - A slot instruction on the PE core is one cycle long, without a memory
//   access or an ext word: a register move, an ALU operation with a register
//   or a 6-bit immediate, a shift, an extension. So can the arithmetic of
//   the extended core be (kv260/MMU.md).
// - It must not write what the branch reads: the flags of a conditional
//   branch, the register of jp/call %rb.
// - A call pushes the return address and a return pops it before the slot
//   runs, so with those the instruction must leave %sp alone.
//
// First, in FDPIC code, a copy into %r15 that repeats the last one is
// dropped: %r15 is set before each direct call and restored after it, and
// the two copies meet between consecutive calls.  %r15 is reserved, which keeps it from the
// generic copy propagation.
//
//===----------------------------------------------------------------------===//

#include "C33.h"
#include "C33InstrInfo.h"
#include "C33Subtarget.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/Support/CommandLine.h"

using namespace llvm;

#define DEBUG_TYPE "c33-delay-slot-filler"

STATISTIC(FilledSlots, "Number of delay slots filled");
STATISTIC(DroppedCopies, "Number of repeated copies into %r15 dropped");

static cl::opt<bool>
    DisableDelaySlotFiller("c33-disable-delay-filler", cl::init(false),
                           cl::desc("Leave C33 branches without delay slots"),
                           cl::Hidden);

namespace {

class C33DelaySlotFiller : public MachineFunctionPass {
public:
  static char ID;
  C33DelaySlotFiller() : MachineFunctionPass(ID) {}

  StringRef getPassName() const override { return "C33 Delay Slot Filler"; }
  bool runOnMachineFunction(MachineFunction &MF) override;
  MachineFunctionProperties getRequiredProperties() const override {
    return MachineFunctionProperties().setNoVRegs();
  }

private:
  const TargetInstrInfo *TII = nullptr;
  const TargetRegisterInfo *TRI = nullptr;
  bool fillBlock(MachineBasicBlock &MBB);
  bool dropRepeatedDPCopies(MachineBasicBlock &MBB);
};

} // namespace

char C33DelaySlotFiller::ID = 0;

INITIALIZE_PASS(C33DelaySlotFiller, DEBUG_TYPE, "C33 Delay Slot Filler", false,
                false)

FunctionPass *llvm::createC33DelaySlotFillerPass() {
  return new C33DelaySlotFiller();
}

// The delayed form of a branch, jump, call or return, or 0.  Bcc is the
// conditional branch pseudo; its condition picks the jrcc.d.
static unsigned delayedOpcode(const MachineInstr &MI) {
  static const unsigned CondDelayed[] = {
      C33::JRGT_D,  C33::JRGE_D,  C33::JRLT_D,  C33::JRLE_D,  C33::JRUGT_D,
      C33::JRUGE_D, C33::JRULT_D, C33::JRULE_D, C33::JREQ_D,  C33::JRNE_D};
  switch (MI.getOpcode()) {
  case C33::Bcc:
    return CondDelayed[MI.getOperand(1).getImm()];
  case C33::JP:
    return C33::JP_D;
  case C33::JPr:
    return C33::JPr_D;
  case C33::CALLsym:
    return C33::CALL_D;
  case C33::CALLr:
    return C33::CALLr_D;
  case C33::RET:
    return C33::RET_D;
  case C33::TAILJMP:
    return C33::JP_D;
  case C33::TAILJMPr:
    return C33::JPr_D;
  default:
    return 0;
  }
}

// One 16-bit cycle without memory or ext.
static bool isSlotInstruction(const MachineInstr &MI) {
  switch (MI.getOpcode()) {
  case C33::MOVrr:
  case C33::LDI:
  case C33::ADDrr:
  case C33::ADDri:
  case C33::SUBrr:
  case C33::SUBri:
  case C33::ANDrr:
  case C33::ANDri:
  case C33::ORrr:
  case C33::ORri:
  case C33::XORrr:
  case C33::XORri:
  case C33::NOTrr:
  case C33::CMPrr:
  case C33::CMPri:
  case C33::SRLrr:
  case C33::SRLri:
  case C33::SRLrihi:
  case C33::SLLrr:
  case C33::SLLri:
  case C33::SLLrihi:
  case C33::SRArr:
  case C33::SRAri:
  case C33::SRArihi:
  case C33::RRrr:
  case C33::RRri:
  case C33::RRrihi:
  case C33::RLrr:
  case C33::RLri:
  case C33::RLrihi:
  case C33::LDBrr:
  case C33::LDUBrr:
  case C33::LDHrr:
  case C33::LDUHrr:
  case C33::DIVREMUW:
  case C33::CLZW:
  case C33::CTZW:
  case C33::FMOVsr:
  case C33::FMOVrs:
  case C33::FMOVss:
  case C33::FMOVdd:
  case C33::FADDS:
  case C33::FSUBS:
  case C33::FMULS:
  case C33::FDIVS:
  case C33::FADDD:
  case C33::FSUBD:
  case C33::FMULD:
  case C33::FDIVD:
  case C33::FCMPS:
  case C33::FCMPD:
  case C33::ITOFS:
  case C33::FTOIS:
  case C33::ITOFD:
  case C33::UTOFD:
  case C33::FTOID:
  case C33::FTOUD:
  case C33::FCVTDS:
  case C33::FCVTSD:
    // ld.w %rd,sign6 with a symbol is expanded with ext; only a number fits.
    return MI.getOpcode() != C33::LDI || MI.getOperand(1).isImm();
  default:
    return false;
  }
}

bool C33DelaySlotFiller::fillBlock(MachineBasicBlock &MBB) {
  bool Changed = false;
  for (MachineBasicBlock::iterator I = MBB.begin(); I != MBB.end(); ++I) {
    unsigned Delayed = delayedOpcode(*I);
    if (!Delayed || I == MBB.begin())
      continue;
    MachineBasicBlock::iterator Prev = std::prev(I);
    while (Prev != MBB.begin() && Prev->isDebugInstr())
      --Prev;
    MachineInstr &Slot = *Prev;
    if (Slot.isDebugInstr() || !isSlotInstruction(Slot))
      continue;

    // Nothing the branch reads may change.
    bool Conflict = false;
    for (const MachineOperand &MO : I->operands()) {
      if (!MO.isReg() || !MO.getReg() || !MO.isUse())
        continue;
      // The argument registers of a call and the result registers of a
      // return are read after the slot runs.
      if ((I->isCall() || I->isReturn()) && MO.isImplicit())
        continue;
      if (Slot.modifiesRegister(MO.getReg(), TRI))
        Conflict = true;
    }
    if (I->getOpcode() == C33::Bcc && Slot.modifiesRegister(C33::PSR, TRI))
      Conflict = true;
    if ((I->isCall() || I->isReturn()) &&
        (Slot.readsRegister(C33::SP, TRI) || Slot.modifiesRegister(C33::SP, TRI)))
      Conflict = true;
    if (Conflict)
      continue;

    // The branch becomes its .d form in place: the condition of Bcc is now
    // the opcode, and the slot instruction runs after it.
    bool WasBcc = I->getOpcode() == C33::Bcc;
    I->setDesc(TII->get(Delayed));
    if (WasBcc)
      I->removeOperand(1);
    Slot.removeFromParent();
    MBB.insertAfter(I, &Slot);
    // The slot is part of the terminator. The next bundle iterator
    // skips it, even if the following instruction also has a slot.
    MIBundleBuilder(MBB, I, std::next(I, 2));
    ++FilledSlots;
    Changed = true;
  }
  return Changed;
}

// A copy %r15 = %rX is dropped while %r15 still holds %rX: since the last
// copy between the two in the block, neither register has been written, and
// no call or inline assembly has run.
bool C33DelaySlotFiller::dropRepeatedDPCopies(MachineBasicBlock &MBB) {
  bool Changed = false;
  Register Held;
  for (MachineInstr &MI : llvm::make_early_inc_range(MBB)) {
    if (MI.getOpcode() == C33::MOVrr && MI.getOperand(0).getReg() == C33::R15) {
      Register Src = MI.getOperand(1).getReg();
      if (Src == Held) {
        MI.eraseFromParent();
        ++DroppedCopies;
        Changed = true;
        continue;
      }
      Held = Src;
      continue;
    }
    // %rX = %r15 makes them equal too.
    if (MI.getOpcode() == C33::MOVrr && MI.getOperand(1).getReg() == C33::R15) {
      Held = MI.getOperand(0).getReg();
      continue;
    }
    if (!Held)
      continue;
    if (MI.isCall() || MI.isInlineAsm() ||
        MI.modifiesRegister(C33::R15, TRI) || MI.modifiesRegister(Held, TRI))
      Held = Register();
  }
  return Changed;
}

bool C33DelaySlotFiller::runOnMachineFunction(MachineFunction &MF) {
  TII = MF.getSubtarget().getInstrInfo();
  TRI = MF.getSubtarget().getRegisterInfo();
  bool Changed = false;
  for (MachineBasicBlock &MBB : MF)
    Changed |= dropRepeatedDPCopies(MBB);
  if (!DisableDelaySlotFiller)
    for (MachineBasicBlock &MBB : MF)
      Changed |= fillBlock(MBB);
  // A call can now consume an argument defined in its slot. The linear
  // register liveness and kill flags from before scheduling are stale.
  if (Changed)
    MF.getRegInfo().invalidateLiveness();
  return Changed;
}
