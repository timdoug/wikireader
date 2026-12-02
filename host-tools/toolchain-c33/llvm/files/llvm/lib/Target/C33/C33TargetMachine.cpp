//===-- C33TargetMachine.cpp - C33 target machine -------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33TargetMachine.h"
#include "C33.h"
#include "C33MachineFunctionInfo.h"
#include "C33TargetTransformInfo.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/CodeGen/Passes.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/CodeGen/TargetPassConfig.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC33Target() {
  RegisterTargetMachine<C33TargetMachine> X(getTheC33Target());
  PassRegistry &PR = *PassRegistry::getPassRegistry();
  initializeC33AsmPrinterPass(PR);
  initializeC33DAGToDAGISelLegacyPass(PR);
  initializeC33DelaySlotFillerPass(PR);
}

C33TargetMachine::C33TargetMachine(const Target &T, const Triple &TT,
                                   StringRef CPU, StringRef FS,
                                   const TargetOptions &Options,
                                   std::optional<Reloc::Model> RM,
                                   std::optional<CodeModel::Model> CM,
                                   CodeGenOptLevel OL, bool JIT)
    : CodeGenTargetMachineImpl(T, TT.computeDataLayout(), TT, CPU, FS, Options,
                               RM.value_or(TT.isOSLinux() ? Reloc::PIC_
                                                          : Reloc::Static),
                               getEffectiveCodeModel(CM, CodeModel::Small), OL),
      TLOF(std::make_unique<TargetLoweringObjectFileELF>()),
      Subtarget(TT, CPU, FS, *this) {
  initAsmInfo();
}

C33TargetMachine::~C33TargetMachine() = default;

MachineFunctionInfo *C33TargetMachine::createMachineFunctionInfo(
    BumpPtrAllocator &Allocator, const Function &F,
    const TargetSubtargetInfo *STI) const {
  return C33MachineFunctionInfo::create<C33MachineFunctionInfo>(Allocator, F,
                                                                STI);
}

namespace {
class C33PassConfig : public TargetPassConfig {
public:
  C33PassConfig(C33TargetMachine &TM, PassManagerBase &PM)
      : TargetPassConfig(TM, PM) {}

  C33TargetMachine &getC33TargetMachine() const {
    return getTM<C33TargetMachine>();
  }

  void addIRPasses() override {
    addPass(createAtomicExpandLegacyPass());
    TargetPassConfig::addIRPasses();
  }

  bool addInstSelector() override {
    addPass(createC33ISelDag(getC33TargetMachine(), getOptLevel()));
    return false;
  }

  void addPreEmitPass() override {
    if (getOptLevel() != CodeGenOptLevel::None)
      addPass(createC33DelaySlotFillerPass());
  }
};
} // namespace

TargetTransformInfo
C33TargetMachine::getTargetTransformInfo(const Function &F) const {
  return TargetTransformInfo(std::make_unique<C33TTIImpl>(this, F));
}

TargetPassConfig *C33TargetMachine::createPassConfig(PassManagerBase &PM) {
  return new C33PassConfig(*this, PM);
}
