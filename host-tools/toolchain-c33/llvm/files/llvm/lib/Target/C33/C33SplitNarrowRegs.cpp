//===-- C33SplitNarrowRegs.cpp - Shorten two-register live ranges ---------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// An operand of several extended instructions is encoded in one or two
// registers. Instruction selection copies the value to such a class directly
// before the instruction. MachineCSE and MachineLICM then merge or hoist these
// copies, which leaves a value in a two-register class across a whole loop,
// where it is spilled although other registers are free. This pass gives such
// a value the general class and inserts one copy before each constrained use.
//
//===----------------------------------------------------------------------===//

#include "C33.h"
#include "C33Subtarget.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"

using namespace llvm;

#define DEBUG_TYPE "c33-split-narrow-regs"

namespace {
class C33SplitNarrowRegs : public MachineFunctionPass {
public:
  static char ID;
  C33SplitNarrowRegs() : MachineFunctionPass(ID) {}

  StringRef getPassName() const override {
    return "C33 two-register live range splitting";
  }

  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.setPreservesCFG();
    MachineFunctionPass::getAnalysisUsage(AU);
  }

  bool runOnMachineFunction(MachineFunction &MF) override;
};
} // namespace

char C33SplitNarrowRegs::ID = 0;

INITIALIZE_PASS(C33SplitNarrowRegs, DEBUG_TYPE,
                "C33 two-register live range splitting", false, false)

bool C33SplitNarrowRegs::runOnMachineFunction(MachineFunction &MF) {
  if (!MF.getSubtarget<C33Subtarget>().hasMMU())
    return false;
  MachineRegisterInfo &MRI = MF.getRegInfo();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  bool Changed = false;

  for (unsigned I = 0, E = MRI.getNumVirtRegs(); I != E; ++I) {
    Register Reg = Register::index2VirtReg(I);
    const TargetRegisterClass *RC = MRI.getRegClassOrNull(Reg);
    if (!RC || RC->getNumRegs() > 2 || !C33::GPRRegClass.hasSubClassEq(RC))
      continue;
    MachineInstr *Def = MRI.getUniqueVRegDef(Reg);
    if (!Def || !Def->isCopy())
      continue;
    if (MRI.hasOneNonDBGUse(Reg) &&
        MRI.use_instr_nodbg_begin(Reg)->getParent() == Def->getParent())
      continue;

    SmallVector<MachineInstr *, 8> Uses;
    for (MachineInstr &MI : MRI.use_nodbg_instructions(Reg))
      if (!MI.isCopy() && !MI.isPHI() && !is_contained(Uses, &MI))
        Uses.push_back(&MI);
    for (MachineInstr *MI : Uses) {
      Register Copy = MRI.createVirtualRegister(RC);
      BuildMI(*MI->getParent(), MI, MI->getDebugLoc(),
              TII.get(TargetOpcode::COPY), Copy)
          .addReg(Reg);
      MI->substituteRegister(Reg, Copy, 0, *MRI.getTargetRegisterInfo());
    }
    MRI.clearKillFlags(Reg);
    MRI.setRegClass(Reg, &C33::GPRRegClass);
    Changed = true;
  }
  return Changed;
}

FunctionPass *llvm::createC33SplitNarrowRegsPass() {
  return new C33SplitNarrowRegs();
}
