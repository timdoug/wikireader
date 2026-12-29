//===-- C33MCTargetDesc.cpp - C33 target descriptions ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33MCTargetDesc.h"
#include "C33InstPrinter.h"
#include "C33MCAsmInfo.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/MC/MCELFObjectWriter.h"
#include "llvm/MC/MCELFStreamer.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCInstrAnalysis.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

#define GET_INSTRINFO_MC_DESC
#define ENABLE_INSTR_PREDICATE_VERIFIER
#include "C33GenInstrInfo.inc"

#define GET_SUBTARGETINFO_MC_DESC
#include "C33GenSubtargetInfo.inc"

#define GET_REGINFO_MC_DESC
#include "C33GenRegisterInfo.inc"

using namespace llvm;

StringRef C33_MC::selectCPU(const Triple &TT, StringRef CPU) {
  if (CPU.empty() || CPU == "generic")
    return TT.isC33MMU() ? "c33mmu" : "generic";
  return CPU;
}

unsigned C33::getRelaxedOpcode(unsigned Opcode) {
  switch (Opcode) {
#define RELAX(OP)                                                              \
  case C33::OP:                                                                \
    return C33::OP##_X1;                                                       \
  case C33::OP##_X1:                                                           \
    return C33::OP##_X2;
#define RELAX_CC(CC) RELAX(JR##CC) RELAX(JR##CC##_D)
    RELAX_CC(GT) RELAX_CC(GE) RELAX_CC(LT) RELAX_CC(LE) RELAX_CC(UGT)
    RELAX_CC(UGE) RELAX_CC(ULT) RELAX_CC(ULE) RELAX_CC(EQ) RELAX_CC(NE)
    RELAX(JP) RELAX(JP_D) RELAX(CALL) RELAX(CALL_D)
#undef RELAX_CC
#undef RELAX
  default:
    return 0;
  }
}

unsigned C33::getLongFormExtWords(unsigned Opcode) {
  switch (Opcode) {
#define LONG(OP)                                                               \
  case C33::OP##_X1:                                                           \
    return 1;                                                                  \
  case C33::OP##_X2:                                                           \
    return 2;
#define LONG_CC(CC) LONG(JR##CC) LONG(JR##CC##_D)
    LONG_CC(GT) LONG_CC(GE) LONG_CC(LT) LONG_CC(LE) LONG_CC(UGT)
    LONG_CC(UGE) LONG_CC(ULT) LONG_CC(ULE) LONG_CC(EQ) LONG_CC(NE)
    LONG(JP) LONG(JP_D) LONG(CALL) LONG(CALL_D)
#undef LONG_CC
#undef LONG
  default:
    return 0;
  }
}

static MCInstrInfo *createC33MCInstrInfo() {
  MCInstrInfo *X = new MCInstrInfo();
  InitC33MCInstrInfo(X);
  return X;
}

static MCRegisterInfo *createC33MCRegisterInfo(const Triple &TT) {
  MCRegisterInfo *X = new MCRegisterInfo();
  // The return address is on the stack; %pc carries its DWARF column.
  InitC33MCRegisterInfo(X, C33::PC);
  return X;
}

static MCSubtargetInfo *createC33MCSubtargetInfo(const Triple &TT,
                                                 StringRef CPU, StringRef FS) {
  CPU = C33_MC::selectCPU(TT, CPU);
  return createC33MCSubtargetInfoImpl(TT, CPU, /*TuneCPU=*/CPU, FS);
}

static MCInstPrinter *createC33MCInstPrinter(const Triple &T,
                                             unsigned SyntaxVariant,
                                             const MCAsmInfo &MAI,
                                             const MCInstrInfo &MII,
                                             const MCRegisterInfo &MRI) {
  if (SyntaxVariant == 0)
    return new C33InstPrinter(MAI, MII, MRI);
  return nullptr;
}

static MCAsmInfo *createC33MCAsmInfo(const MCRegisterInfo &MRI,
                                     const Triple &TT,
                                     const MCTargetOptions &Options) {
  MCAsmInfo *MAI = new C33MCAsmInfo(TT, Options);
  // On entry the CFA is %sp + 4, and the return address the call pushed is
  // at CFA - 4.
  unsigned SP = MRI.getDwarfRegNum(C33::SP, true);
  unsigned RA = MRI.getDwarfRegNum(C33::PC, true);
  MAI->addInitialFrameState(MCCFIInstruction::cfiDefCfa(nullptr, SP, 4));
  MAI->addInitialFrameState(MCCFIInstruction::createOffset(nullptr, RA, -4));
  return MAI;
}

namespace {
// The core variant goes into the top byte of e_flags, where gas puts it;
// binutils' linker reports an error for objects of different cores.
class C33TargetELFStreamer : public MCTargetStreamer {
public:
  C33TargetELFStreamer(MCStreamer &S, const MCSubtargetInfo &STI)
      : MCTargetStreamer(S) {
    ELFObjectWriter &W = static_cast<MCELFStreamer &>(S).getWriter();
    unsigned Flags = W.getELFHeaderEFlags() & ~ELF::EF_C33_CORE_MASK;
    if (STI.hasFeature(C33::FeatureMMU))
      Flags |= ELF::EF_C33_CORE_MMU;
    else if (STI.hasFeature(C33::FeaturePE))
      Flags |= ELF::EF_C33_CORE_PE;
    // Linux userland without an MMU is FDPIC.
    const Triple &TT = STI.getTargetTriple();
    if (TT.isOSLinux() && !TT.isC33MMU())
      Flags |= ELF::EF_C33_FDPIC;
    W.setELFHeaderEFlags(Flags);
  }
};

class C33MCInstrAnalysis : public MCInstrAnalysis {
public:
  explicit C33MCInstrAnalysis(const MCInstrInfo *Info)
      : MCInstrAnalysis(Info) {}

  bool evaluateBranch(const MCInst &Inst, uint64_t Addr, uint64_t Size,
                      uint64_t &Target) const override {
    const MCInstrDesc &Desc = Info->get(Inst.getOpcode());
    if (Desc.getNumOperands() == 0 ||
        Desc.operands()[0].OperandType != MCOI::OPERAND_PCREL ||
        !Inst.getOperand(0).isImm())
      return false;
    // The displacement counts halfwords from the branch itself.
    Target = Addr + Inst.getOperand(0).getImm() * 2;
    return true;
  }
};
} // namespace

static MCTargetStreamer *
createC33ObjectTargetStreamer(MCStreamer &S, const MCSubtargetInfo &STI) {
  return new C33TargetELFStreamer(S, STI);
}

static MCInstrAnalysis *createC33InstrAnalysis(const MCInstrInfo *Info) {
  return new C33MCInstrAnalysis(Info);
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC33TargetMC() {
  Target &T = getTheC33Target();
  TargetRegistry::RegisterMCAsmInfo(T, createC33MCAsmInfo);
  TargetRegistry::RegisterMCInstrInfo(T, createC33MCInstrInfo);
  TargetRegistry::RegisterMCRegInfo(T, createC33MCRegisterInfo);
  TargetRegistry::RegisterMCSubtargetInfo(T, createC33MCSubtargetInfo);
  TargetRegistry::RegisterMCCodeEmitter(T, createC33MCCodeEmitter);
  TargetRegistry::RegisterMCAsmBackend(T, createC33AsmBackend);
  TargetRegistry::RegisterMCInstPrinter(T, createC33MCInstPrinter);
  TargetRegistry::RegisterMCInstrAnalysis(T, createC33InstrAnalysis);
  TargetRegistry::RegisterObjectTargetStreamer(T, createC33ObjectTargetStreamer);
}
