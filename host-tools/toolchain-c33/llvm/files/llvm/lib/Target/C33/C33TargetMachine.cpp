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
#include "MCTargetDesc/C33BaseInfo.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/CodeGen/MachineModuleInfoImpls.h"
#include "llvm/CodeGen/Passes.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/CodeGen/TargetPassConfig.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCSectionELF.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC33Target() {
  RegisterTargetMachine<C33TargetMachine> X(getTheC33Target());
  PassRegistry &PR = *PassRegistry::getPassRegistry();
  initializeC33AsmPrinterPass(PR);
  initializeC33DAGToDAGISelLegacyPass(PR);
  initializeC33DelaySlotFillerPass(PR);
  initializeC33SplitNarrowRegsPass(PR);
}

namespace {
class C33TargetObjectFile : public TargetLoweringObjectFileELF {
public:
  void Initialize(MCContext &Ctx, const TargetMachine &TM) override {
    TargetLoweringObjectFileELF::Initialize(Ctx, TM);
    if (TM.getTargetTriple().isOSLinux() && TM.getTargetTriple().isC33MMU()) {
      // The LSDA is at a fixed distance; a personality routine or type info,
      // which can be in another module, has a word in the data segment.
      LSDAEncoding = dwarf::DW_EH_PE_pcrel | dwarf::DW_EH_PE_sdata4;
      PersonalityEncoding = TTypeEncoding = dwarf::DW_EH_PE_pcrel |
                                            dwarf::DW_EH_PE_sdata4 |
                                            dwarf::DW_EH_PE_indirect;
    } else if (TM.getTargetTriple().isOSLinux()) {
      // FDPIC text and data can move independently. The LSDA is in text,
      // while the personality descriptor and RTTI are reached via data.
      LSDAEncoding = dwarf::DW_EH_PE_pcrel | dwarf::DW_EH_PE_sdata4;
      PersonalityEncoding = TTypeEncoding =
          dwarf::DW_EH_PE_datarel | dwarf::DW_EH_PE_sdata4 |
          dwarf::DW_EH_PE_indirect;
    }
  }

  // C33 Linux ELF: a large variable goes in .ldata or .lbss, so that the
  // others stay within 64 MB of __dp.
  MCSection *SelectSectionForGlobal(const GlobalObject *GO, SectionKind Kind,
                                    const TargetMachine &TM) const override {
    const Triple &TT = TM.getTargetTriple();
    auto *Var = dyn_cast<GlobalVariable>(GO);
    if (!Var || !TT.isOSLinux() || !TT.isC33MMU() ||
        !(Kind.isBSS() || Kind.isData()) ||
        GO->getDataLayout().getTypeAllocSize(Var->getValueType()) <=
            C33::LargeDataThreshold)
      return TargetLoweringObjectFileELF::SelectSectionForGlobal(GO, Kind, TM);
    std::string Name = Kind.isBSS() ? ".lbss" : ".ldata";
    unsigned Type = Kind.isBSS() ? ELF::SHT_NOBITS : ELF::SHT_PROGBITS;
    unsigned Flags = ELF::SHF_ALLOC | ELF::SHF_WRITE;
    const Comdat *C = GO->getComdat();
    if (C)
      Flags |= ELF::SHF_GROUP;
    if (C || TM.getDataSections())
      Name += ("." + TM.getSymbol(GO)->getName()).str();
    return getContext().getELFSection(
        Name, Type, Flags, 0, C ? C->getName() : "",
        C && C->getSelectionKind() == Comdat::Any);
  }

  void emitPersonalityValueImpl(MCStreamer &Streamer, const DataLayout &DL,
                                const MCSymbol *Sym,
                                const MachineModuleInfo *MMI) const override {
    if ((getPersonalityEncoding() & 0x70) != dwarf::DW_EH_PE_datarel) {
      TargetLoweringObjectFileELF::emitPersonalityValueImpl(Streamer, DL, Sym,
                                                           MMI);
      return;
    }
    MCContext &Ctx = Streamer.getContext();
    Streamer.emitValue(MCSpecifierExpr::create(MCSymbolRefExpr::create(Sym, Ctx),
                                              C33::S_FUNCDESC, Ctx),
                       DL.getPointerSize());
  }

  const MCExpr *getTTypeGlobalReference(const GlobalValue *GV, unsigned Encoding,
                                       const TargetMachine &TM,
                                       MachineModuleInfo *MMI,
                                       MCStreamer &Streamer) const override {
    if ((Encoding & 0x70) != dwarf::DW_EH_PE_datarel)
      return TargetLoweringObjectFileELF::getTTypeGlobalReference(
          GV, Encoding, TM, MMI, Streamer);

    MCSymbol *Stub = getSymbolWithGlobalValueBase(GV, ".DW.stub", TM);
    auto &Entry = MMI->getObjFileInfo<MachineModuleInfoELF>().getGVStubEntry(Stub);
    if (!Entry.getPointer())
      Entry = {TM.getSymbol(GV), !GV->hasLocalLinkage()};
    MCContext &Ctx = Streamer.getContext();
    return MCSpecifierExpr::create(MCSymbolRefExpr::create(Stub, Ctx),
                                   C33::S_DPREL, Ctx);
  }
};
} // namespace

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
      TLOF(std::make_unique<C33TargetObjectFile>()),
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

  void addPreRegAlloc() override {
    if (getOptLevel() != CodeGenOptLevel::None)
      addPass(createC33SplitNarrowRegsPass());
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
