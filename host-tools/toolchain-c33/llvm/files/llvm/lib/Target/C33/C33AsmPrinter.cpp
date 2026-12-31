//===-- C33AsmPrinter.cpp - C33 assembly printer --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Lowers MachineInstrs to MCInsts.  The code generator's pseudos become the
// ext words and base instruction they stand for, in the shortest form the
// operands allow; branches, jumps and calls stay one instruction, which the
// assembler relaxes when the target is out of reach.
//
//===----------------------------------------------------------------------===//

#include "C33.h"
#include "C33InstrInfo.h"
#include "C33Subtarget.h"
#include "C33TargetMachine.h"
#include "MCTargetDesc/C33BaseInfo.h"
#include "MCTargetDesc/C33InstPrinter.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/CodeGen/AsmPrinter.h"
#include "llvm/CodeGen/MachineConstantPool.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstr.h"
#include "llvm/CodeGen/MachineJumpTableInfo.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Module.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include <map>
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCSectionELF.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/MCSymbol.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "asm-printer"

namespace {

class C33AsmPrinter : public AsmPrinter {
public:
  C33AsmPrinter(TargetMachine &TM, std::unique_ptr<MCStreamer> Streamer)
      : AsmPrinter(TM, std::move(Streamer), ID) {}

  StringRef getPassName() const override { return "C33 Assembly Printer"; }

  void emitInstruction(const MachineInstr *MI) override;
  void emitEndOfAsmFile(Module &M) override;
  const MCExpr *lowerConstant(const Constant *CV, const Constant *BaseCV,
                              uint64_t Offset) override;
  void emitXXStructor(const DataLayout &DL, const Constant *CV) override;
  bool PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                       const char *ExtraCode, raw_ostream &O) override;
  bool PrintAsmMemoryOperand(const MachineInstr *MI, unsigned OpNo,
                             const char *ExtraCode, raw_ostream &O) override;

  static char ID;

private:
  MCOperand lowerOperand(const MachineOperand &MO) const;
  const MCExpr *symbolExpr(const MachineOperand &MO) const;
  void lowerToMCInst(const MachineInstr *MI, MCInst &Out) const;

  void emit(unsigned Opcode, std::initializer_list<MCOperand> Ops);
  void emitExt(uint32_t Imm13) {
    emit(C33::EXT, {MCOperand::createImm(Imm13 & 0x1fff)});
  }
  void emitExtExpr(const MCExpr *E, C33::Specifier S);

  void expandImm6(unsigned Opcode, MCRegister Rd, int64_t Imm, bool Signed);
  void expandMem(const MachineInstr *MI, unsigned RBOpc, unsigned SPOpc,
                 unsigned AccessSize);
  MCOperand vectorReg(const MachineOperand &MO) const;
  void expandVectorMem(const MachineInstr *MI, unsigned RBOpc, unsigned SPOpc);
  void expandFrameAddr(const MachineInstr *MI);

  // FDPIC pool words: the label of each, and the value it holds.
  // Each entry's label, its words and their specifiers.
  struct PoolEntry {
    MCSymbol *Label;
    const MCExpr *Sym;
    unsigned Kind;
    // C33 Linux ELF: the name in ".refptr.NAME", for a word that a COMDAT
    // group shares between object files, or empty.
    std::string Shared;
  };
  SmallVector<PoolEntry, 0> PoolWords;
  std::map<std::pair<std::string, unsigned>, MCSymbol *> PoolIndex;
  MCSymbol *poolWord(const MachineOperand &MO, unsigned Kind);
  void expandLLSC(const MachineInstr *MI);
  void expandMaskedAtomic(const MachineInstr *MI);
  void emitBranchNE(MCSymbol *S);
  void expandDPOffset(const MCExpr *E, unsigned Opcode, MCRegister Rd);
  void expandPairMem(const MachineInstr *MI, bool IsStore);
  void expandWordMem(const MachineInstr *MI, MCRegister Data, unsigned Add,
                     unsigned RBOpc, unsigned SPOpc, unsigned AccessSize);
  bool isFDPIC() const {
    return TM.getTargetTriple().isOSLinux() && !TM.getTargetTriple().isC33MMU();
  }
  bool isLinuxELF() const {
    return TM.getTargetTriple().isOSLinux() && TM.getTargetTriple().isC33MMU();
  }
};

} // namespace

char C33AsmPrinter::ID = 0;

INITIALIZE_PASS(C33AsmPrinter, "c33-asm-printer", "C33 Assembly Printer",
                false, false)

const MCExpr *C33AsmPrinter::symbolExpr(const MachineOperand &MO) const {
  MCSymbol *Sym;
  int64_t Offset = 0;
  switch (MO.getType()) {
  case MachineOperand::MO_MachineBasicBlock:
    Sym = MO.getMBB()->getSymbol();
    break;
  case MachineOperand::MO_GlobalAddress:
    Sym = getSymbol(MO.getGlobal());
    Offset = MO.getOffset();
    break;
  case MachineOperand::MO_ExternalSymbol:
    Sym = GetExternalSymbolSymbol(MO.getSymbolName());
    Offset = MO.getOffset();
    break;
  case MachineOperand::MO_BlockAddress:
    Sym = GetBlockAddressSymbol(MO.getBlockAddress());
    Offset = MO.getOffset();
    break;
  case MachineOperand::MO_JumpTableIndex:
    Sym = GetJTISymbol(MO.getIndex());
    break;
  case MachineOperand::MO_ConstantPoolIndex:
    Sym = GetCPISymbol(MO.getIndex());
    Offset = MO.getOffset();
    break;
  default:
    llvm_unreachable("not a symbolic operand");
  }
  const MCExpr *E = MCSymbolRefExpr::create(Sym, OutContext);
  if (Offset)
    E = MCBinaryExpr::createAdd(E, MCConstantExpr::create(Offset, OutContext),
                                OutContext);
  return E;
}

MCOperand C33AsmPrinter::lowerOperand(const MachineOperand &MO) const {
  switch (MO.getType()) {
  case MachineOperand::MO_Register:
    return MCOperand::createReg(MO.getReg());
  case MachineOperand::MO_Immediate:
    return MCOperand::createImm(MO.getImm());
  case MachineOperand::MO_MachineBasicBlock:
  case MachineOperand::MO_GlobalAddress:
  case MachineOperand::MO_ExternalSymbol:
  case MachineOperand::MO_BlockAddress:
  case MachineOperand::MO_JumpTableIndex:
  case MachineOperand::MO_ConstantPoolIndex:
    return MCOperand::createExpr(symbolExpr(MO));
  default:
    llvm_unreachable("unexpected operand type");
  }
}

void C33AsmPrinter::lowerToMCInst(const MachineInstr *MI, MCInst &Out) const {
  Out.setOpcode(MI->getOpcode());
  for (const MachineOperand &MO : MI->operands()) {
    if (MO.isReg() && MO.isImplicit())
      continue;
    if (MO.isRegMask())
      continue;
    Out.addOperand(lowerOperand(MO));
  }
}

void C33AsmPrinter::emit(unsigned Opcode,
                         std::initializer_list<MCOperand> Ops) {
  MCInst I;
  I.setOpcode(Opcode);
  for (const MCOperand &Op : Ops)
    I.addOperand(Op);
  EmitToStreamer(*OutStreamer, I);
}

void C33AsmPrinter::emitExtExpr(const MCExpr *E, C33::Specifier S) {
  emit(C33::EXT,
       {MCOperand::createExpr(MCSpecifierExpr::create(E, S, OutContext))});
}

// An instruction with a sign6 or imm6 operand, widened by ext words.
void C33AsmPrinter::expandImm6(unsigned Opcode, MCRegister Rd, int64_t Imm,
                               bool Signed) {
  uint32_t V = static_cast<uint32_t>(Imm);
  bool Tied = Opcode != C33::LDI && Opcode != C33::CMPri;
  auto Emit = [&](int64_t Field) {
    if (Tied)
      emit(Opcode, {MCOperand::createReg(Rd), MCOperand::createReg(Rd),
                    MCOperand::createImm(Field)});
    else
      emit(Opcode, {MCOperand::createReg(Rd), MCOperand::createImm(Field)});
  };
  switch (C33::extWordsForImm6(Imm, Signed)) {
  case 0:
    Emit(Imm);
    return;
  case 1:
    emitExt(C33::immMid13(V));
    break;
  default:
    emitExt(C33::immHi13(V));
    emitExt(C33::immMid13(V));
    break;
  }
  // The field holds the low six bits; a signed field prints them as its
  // range reads them (the encoding is the same).
  int64_t Lo = C33::immLo6(V);
  Emit(Signed && Opcode != C33::LDI ? SignExtend64<6>(Lo) : Lo);
}

// A load or store at a base plus an offset.  [%sp+imm6] counts units of the
// access size; with ext words the offset is in bytes.  [%rb] takes an
// unsigned ext displacement.
void C33AsmPrinter::expandMem(const MachineInstr *MI, unsigned RBOpc,
                              unsigned SPOpc, unsigned AccessSize) {
  expandWordMem(MI, MI->getOperand(0).getReg(), 0, RBOpc, SPOpc, AccessSize);
}

// Spill or reload a pair of integer registers. A load with its base in the pair
// loads that half last.
void C33AsmPrinter::expandPairMem(const MachineInstr *MI, bool IsStore) {
  const MCRegisterInfo &MRI = *OutContext.getRegisterInfo();
  MCRegister Pair = MI->getOperand(0).getReg();
  MCRegister Lo = MRI.getSubReg(Pair, C33::sub_lo);
  MCRegister Hi = MRI.getSubReg(Pair, C33::sub_hi);
  unsigned RBOpc = IsStore ? C33::STW_RB : C33::LDW_RB;
  unsigned SPOpc = IsStore ? C33::STW_SP : C33::LDW_SP;
  bool HiFirst = !IsStore && MI->getOperand(1).getReg() == Lo;
  if (HiFirst)
    expandWordMem(MI, Hi, 4, RBOpc, SPOpc, 4);
  expandWordMem(MI, Lo, 0, RBOpc, SPOpc, 4);
  if (!HiFirst)
    expandWordMem(MI, Hi, 4, RBOpc, SPOpc, 4);
}

void C33AsmPrinter::expandWordMem(const MachineInstr *MI, MCRegister Data,
                                  unsigned Add, unsigned RBOpc, unsigned SPOpc,
                                  unsigned AccessSize) {
  MCRegister Base = MI->getOperand(1).getReg();
  // FDPIC: the module's own data, at its offset from __dp in two ext words.
  if (!MI->getOperand(2).isImm()) {
    MachineOperand Sym = MI->getOperand(2);
    Sym.setOffset(Sym.getOffset() + Add);
    const MCExpr *E = symbolExpr(Sym);
    emitExtExpr(E, C33::S_DOFF_HI);
    emitExtExpr(E, C33::S_DOFF_LO);
    emit(RBOpc, {MCOperand::createReg(Data), MCOperand::createReg(Base)});
    return;
  }
  int64_t Off = MI->getOperand(2).getImm() + Add;
  assert(Off >= 0 && "negative displacement");
  uint32_t V = static_cast<uint32_t>(Off);

  if (Base == C33::SP) {
    auto EmitSP = [&](int64_t Field) {
      emit(SPOpc, {MCOperand::createReg(Data), MCOperand::createReg(C33::SP),
                   MCOperand::createImm(Field)});
    };
    if (Off % AccessSize == 0 && Off / AccessSize < 64) {
      EmitSP(Off / AccessSize);
      return;
    }
    if (isUInt<19>(Off)) {
      emitExt(C33::immMid13(V));
    } else {
      emitExt(C33::immHi13(V));
      emitExt(C33::immMid13(V));
    }
    EmitSP(C33::immLo6(V));
    return;
  }

  switch (C33::extWordsForDisp(V)) {
  case 0:
    break;
  case 1:
    emitExt(V);
    break;
  default:
    emitExt(V >> 13);
    emitExt(V);
    break;
  }
  emit(RBOpc, {MCOperand::createReg(Data), MCOperand::createReg(Base)});
}

// Lane transfers and memory operations name the enclosing SIMD register.
MCOperand C33AsmPrinter::vectorReg(const MachineOperand &MO) const {
  MCRegister Reg = MO.getReg();
  if (!C33::VRRegClass.contains(Reg)) {
    unsigned Sub = C33::FPRRegClass.contains(Reg) ? C33::sub_s : C33::sub_d;
    Reg = OutContext.getRegisterInfo()->getMatchingSuperReg(Reg, Sub,
                                                           &C33::VRRegClass);
  }
  return MCOperand::createReg(Reg);
}

// A vector load or store. The displacement is in range: SelectAddrV and
// eliminateFrameIndex see to that.
void C33AsmPrinter::expandVectorMem(const MachineInstr *MI, unsigned RBOpc,
                                    unsigned SPOpc) {
  MCRegister Base = MI->getOperand(1).getReg();
  emit(Base == C33::SP ? SPOpc : RBOpc,
       {vectorReg(MI->getOperand(0)),
        MCOperand::createReg(Base),
        MCOperand::createImm(MI->getOperand(2).getImm())});
}

// The pool entry of a kind (C33::PoolKind) for a symbol.
MCSymbol *C33AsmPrinter::poolWord(const MachineOperand &MO, unsigned Kind) {
  const MCExpr *E = symbolExpr(MO);
  std::string Key;
  raw_string_ostream OS(Key);
  MAI.printExpr(OS, *E);
  auto [It, Inserted] = PoolIndex.try_emplace({Key, Kind}, nullptr);
  if (Inserted) {
    // An imported address has one word per module: the name from GCC, which
    // is hidden and in a COMDAT group (c33_output_shared_address).
    std::string Shared;
    if (isLinuxELF() && Kind == C33::POOL_ADDR &&
        !(MO.isGlobal() && MO.getGlobal()->hasLocalLinkage()) &&
        all_of(Key, [](char C) {
          return isAlnum(C) || C == '_' || C == '.' || C == '$';
        }))
      Shared = Key;
    It->second = Shared.empty()
                     ? OutContext.createTempSymbol("pool")
                     : OutContext.getOrCreateSymbol(".refptr." + Shared);
    PoolWords.push_back({It->second, E, Kind, Shared});
  }
  return It->second;
}

// The pool entries go in .data, private to each process, or
// in C33 Linux ELF in .data.rel.ro, which is read-only once relocated.
void C33AsmPrinter::emitEndOfAsmFile(Module &M) {
  if (PoolWords.empty())
    return;
  MCSection *Section = isLinuxELF()
                           ? getObjFileLowering().getDataRelROSection()
                           : getObjFileLowering().getDataSection();
  OutStreamer->switchSection(Section);
  OutStreamer->emitValueToAlignment(Align(4));
  auto Word = [&](const MCExpr *E, C33::Specifier S) {
    if (S != C33::S_None)
      E = MCSpecifierExpr::create(E, S, OutContext);
    OutStreamer->emitValue(E, 4);
  };
  for (const PoolEntry &P : PoolWords) {
    if (!P.Shared.empty()) {
      OutStreamer->switchSection(OutContext.getELFSection(
          ".data.rel.ro.c33." + P.Shared, ELF::SHT_PROGBITS,
          ELF::SHF_ALLOC | ELF::SHF_WRITE | ELF::SHF_GROUP, 0,
          ".refptr." + P.Shared,
          /*IsComdat=*/true));
      OutStreamer->emitValueToAlignment(Align(4));
      OutStreamer->emitSymbolAttribute(P.Label, MCSA_Weak);
      OutStreamer->emitSymbolAttribute(P.Label, MCSA_Hidden);
      OutStreamer->emitSymbolAttribute(P.Label, MCSA_ELF_TypeObject);
      OutStreamer->emitELFSize(P.Label, MCConstantExpr::create(4, OutContext));
      OutStreamer->emitLabel(P.Label);
      Word(P.Sym, C33::S_None);
      OutStreamer->switchSection(Section);
      continue;
    }
    OutStreamer->emitLabel(P.Label);
    switch (P.Kind) {
    case C33::POOL_ADDR:
      Word(P.Sym, C33::S_None);
      break;
    case C33::POOL_FUNCDESC:
      Word(P.Sym, C33::S_FUNCDESC);
      break;
    case C33::POOL_TLSLE:
      Word(P.Sym, C33::S_TLSLE);
      break;
    case C33::POOL_TLSIE:
      Word(P.Sym, C33::S_TLSIE);
      break;
    case C33::POOL_TLSGD:
      Word(P.Sym, C33::S_TLSMOD);
      Word(P.Sym, C33::S_TLSOFF);
      break;
    }
  }
}

// FDPIC: a function's address in data is its canonical descriptor's.
const MCExpr *C33AsmPrinter::lowerConstant(const Constant *CV,
                                           const Constant *BaseCV,
                                           uint64_t Offset) {
  if (isFDPIC())
    if (auto *GV = dyn_cast<GlobalValue>(CV->stripPointerCasts()))
      if (isa_and_nonnull<Function>(GV->getAliaseeObject()))
        return MCSpecifierExpr::create(
            MCSymbolRefExpr::create(getSymbol(GV), OutContext),
            C33::S_FUNCDESC, OutContext);
  return AsmPrinter::lowerConstant(CV, BaseCV, Offset);
}

// The constructor tables hold entry points, which startup code calls with
// the module's own %r15.
void C33AsmPrinter::emitXXStructor(const DataLayout &DL, const Constant *CV) {
  if (isFDPIC())
    if (auto *GV = dyn_cast<GlobalValue>(CV->stripPointerCasts())) {
      OutStreamer->emitValue(
          MCSymbolRefExpr::create(getSymbol(GV), OutContext), 4);
      return;
    }
  AsmPrinter::emitXXStructor(DL, CV);
}

// The address of a frame object: its base register plus the offset.
void C33AsmPrinter::expandFrameAddr(const MachineInstr *MI) {
  MCRegister Rd = MI->getOperand(0).getReg();
  MCRegister Base = MI->getOperand(1).getReg();
  int64_t Off = MI->getOperand(2).getImm();
  if (Base == C33::SP)
    emit(C33::LDsr, {MCOperand::createReg(Rd), MCOperand::createReg(C33::SP)});
  else if (Base != Rd)
    emit(C33::MOVrr, {MCOperand::createReg(Rd), MCOperand::createReg(Base)});
  if (Off)
    expandImm6(C33::ADDri, Rd, Off, /*Signed=*/false);
}

// Opcode, add or sub, applies the 32-bit offset of a symbol from __dp to Rd.
void C33AsmPrinter::expandDPOffset(const MCExpr *E, unsigned Opcode,
                                   MCRegister Rd) {
  emitExtExpr(E, C33::S_DPOFF_H);
  emitExtExpr(E, C33::S_DPOFF_M);
  emit(Opcode, {MCOperand::createReg(Rd), MCOperand::createReg(Rd),
                MCOperand::createExpr(
                    MCSpecifierExpr::create(E, C33::S_DPOFF_L, OutContext))});
}

// Compare-and-swap and exchange on the extended core:
//
//   1: ll.w %dst,[%ptr]
//      cmp  %dst,%cmp        compare-and-swap only
//      jrne 2f
//      sc.w %new,[%ptr]
//      jrne 1b
//   2:
//
// Eight bytes use ll.d and sc.d, and compare each word.
void C33AsmPrinter::expandLLSC(const MachineInstr *MI) {
  const MCRegisterInfo &MRI = *OutContext.getRegisterInfo();
  unsigned Opcode = MI->getOpcode();
  bool Pair = Opcode == C33::LLSC_CMP_SWAP64 || Opcode == C33::LLSC_SWAP64;
  bool Cas = Opcode == C33::LLSC_CMP_SWAP32 || Opcode == C33::LLSC_CMP_SWAP64;
  auto Reg = [&](unsigned I) {
    return MCOperand::createReg(MI->getOperand(I).getReg());
  };
  MCOperand Dst = Reg(0), Ptr = Reg(1);
  MCOperand New = Reg(MI->getNumExplicitOperands() - 1);
  MCSymbol *Loop = OutContext.createTempSymbol();
  MCSymbol *Done = OutContext.createTempSymbol();
  OutStreamer->emitLabel(Loop);
  emit(Pair ? C33::LLD : C33::LLW, {Dst, Ptr});
  if (Cas && Pair) {
    for (unsigned I : {0, 1}) {
      emit(C33::CMPrr,
           {MCOperand::createReg(MRI.getSubReg(
                Dst.getReg(), I ? C33::sub_hi : C33::sub_lo)),
            Reg(2 + I)});
      emitBranchNE(Done);
    }
  } else if (Cas) {
    emit(C33::CMPrr, {Dst, Reg(2)});
    emitBranchNE(Done);
  }
  emit(Pair ? C33::SCD : C33::SCW, {New, Ptr});
  emitBranchNE(Loop);
  OutStreamer->emitLabel(Done);
}

void C33AsmPrinter::emitBranchNE(MCSymbol *S) {
  emit(C33::JRNE,
       {MCOperand::createExpr(MCSymbolRefExpr::create(S, OutContext))});
}

// The single core: interrupts are masked around the load, the comparison and
// the store. Eight bytes are two words, the second at [%ptr+4].
void C33AsmPrinter::expandMaskedAtomic(const MachineInstr *MI) {
  unsigned Opcode = MI->getOpcode();
  bool Cas = Opcode == C33::ATOMIC_CMP_SWAP32 ||
             Opcode == C33::ATOMIC_CMP_SWAP64;
  bool Store = Opcode != C33::ATOMIC_LOAD64;
  unsigned Words = Opcode == C33::ATOMIC_CMP_SWAP32 ||
                           Opcode == C33::ATOMIC_SWAP32
                       ? 1
                       : 2;
  auto Reg = [&](unsigned I) {
    return MCOperand::createReg(MI->getOperand(I).getReg());
  };
  MCOperand Ptr = Reg(Words);
  MCOperand Tmp = MCOperand::createReg(C33::R13);
  MCOperand PSR = MCOperand::createReg(C33::PSR);
  emit(C33::LDsr, {Tmp, PSR});
  emit(C33::PSRCLR, {MCOperand::createImm(4)});
  for (unsigned I = 0; I != Words; ++I) {
    if (I)
      emitExt(4);
    emit(C33::LDW_RB, {Reg(I), Ptr});
  }
  MCSymbol *Done = nullptr;
  if (Cas) {
    Done = OutContext.createTempSymbol();
    for (unsigned I = 0; I != Words; ++I) {
      emit(C33::CMPrr, {Reg(I), Reg(Words + 1 + I)});
      emitBranchNE(Done);
    }
  }
  if (Store) {
    unsigned New = Words + 1 + (Cas ? Words : 0);
    for (unsigned I = 0; I != Words; ++I) {
      if (I)
        emitExt(4);
      emit(C33::STW_RB, {Reg(New + I), Ptr});
    }
  }
  if (Done)
    OutStreamer->emitLabel(Done);
  emit(C33::STsr, {PSR, Tmp});
}

static unsigned branchOpcode(int64_t CC) {
  static const unsigned Opcodes[] = {C33::JRGT,  C33::JRGE,  C33::JRLT,
                                     C33::JRLE,  C33::JRUGT, C33::JRUGE,
                                     C33::JRULT, C33::JRULE, C33::JREQ,
                                     C33::JRNE};
  assert(CC >= 0 && CC < C33::COND_INVALID && "invalid condition");
  return Opcodes[CC];
}

void C33AsmPrinter::emitInstruction(const MachineInstr *MI) {
  C33_MC::verifyInstructionPredicates(MI->getOpcode(),
                                      getSubtargetInfo().getFeatureBits());

  switch (MI->getOpcode()) {
  case C33::LI:
    if (MI->getOperand(1).isImm()) {
      expandImm6(C33::LDI, MI->getOperand(0).getReg(),
                 MI->getOperand(1).getImm(), /*Signed=*/true);
      return;
    }
    [[fallthrough]];
  case C33::LA: {
    const MCExpr *E = symbolExpr(MI->getOperand(1));
    emitExtExpr(E, C33::S_H);
    emitExtExpr(E, C33::S_M);
    emit(C33::LDI, {MCOperand::createReg(MI->getOperand(0).getReg()),
                    MCOperand::createExpr(
                        MCSpecifierExpr::create(E, C33::S_L, OutContext))});
    return;
  }
  case C33::LDPOOL: {
    MCSymbol *Word = poolWord(MI->getOperand(2), MI->getOperand(3).getImm());
    const MCExpr *E = MCSymbolRefExpr::create(Word, OutContext);
    emitExtExpr(E, C33::S_DOFF_HI);
    emitExtExpr(E, C33::S_DOFF_LO);
    emit(C33::LDW_RB, {MCOperand::createReg(MI->getOperand(0).getReg()),
                       MCOperand::createReg(MI->getOperand(1).getReg())});
    return;
  }
  case C33::DPADD:
  case C33::POOLADD: {
    // ext; ext; add %rd,%rs is %rd = %rs + the 26-bit immediate.
    const MCExpr *E =
        MI->getOpcode() == C33::DPADD
            ? symbolExpr(MI->getOperand(2))
            : MCSymbolRefExpr::create(
                  poolWord(MI->getOperand(2), MI->getOperand(3).getImm()),
                  OutContext);
    MCOperand Rd = MCOperand::createReg(MI->getOperand(0).getReg());
    emitExtExpr(E, C33::S_DOFF_HI);
    emitExtExpr(E, C33::S_DOFF_LO);
    emit(C33::ADDrr, {Rd, Rd, MCOperand::createReg(MI->getOperand(1).getReg())});
    return;
  }
  case C33::GETDP: {
    // A %pc read in a delay slot gives the address of the word after the
    // slot, and __dp is that less the offset of the word from __dp:
    //
    //      jp.d  .+4
    //      ld.w  %rd,%pc
    //   1: ext   dpoff_h(1b)
    //      ext   dpoff_m(1b)
    //      sub   %rd,dpoff_l(1b)
    MCRegister Rd = MI->getOperand(0).getReg();
    MCSymbol *Here = OutContext.createTempSymbol();
    const MCExpr *E = MCSymbolRefExpr::create(Here, OutContext);
    emit(C33::JP_D, {MCOperand::createExpr(E)});
    emit(C33::LDsr, {MCOperand::createReg(Rd), MCOperand::createReg(C33::PC)});
    OutStreamer->emitLabel(Here);
    expandDPOffset(E, C33::SUBri, Rd);
    return;
  }
  case C33::DPFAR: {
    MCRegister Rd = MI->getOperand(0).getReg();
    MCRegister DP = MI->getOperand(1).getReg();
    if (Rd != DP)
      emit(C33::MOVrr, {MCOperand::createReg(Rd), MCOperand::createReg(DP)});
    expandDPOffset(symbolExpr(MI->getOperand(2)), C33::ADDri, Rd);
    return;
  }
  case C33::LDTP:
    emit(C33::LDsr, {MCOperand::createReg(MI->getOperand(0).getReg()),
                     MCOperand::createReg(C33::TP)});
    return;
  case C33::UDIVREM: {
    MCOperand Q = MCOperand::createReg(MI->getOperand(0).getReg());
    emit(C33::DIVREMUW, {Q, Q, MCOperand::createReg(MI->getOperand(3).getReg())});
    if (!MI->getOperand(1).isDead())
      emit(C33::LDsr, {MCOperand::createReg(MI->getOperand(1).getReg()),
                       MCOperand::createReg(C33::ALR)});
    return;
  }
  case C33::DINSHI: {
    MCOperand V = vectorReg(MI->getOperand(0));
    emit(C33::VINSW, {V, V, MCOperand::createImm(1), lowerOperand(MI->getOperand(2))});
    return;
  }
  case C33::DGETHI:
    emit(C33::VGETW, {lowerOperand(MI->getOperand(0)), vectorReg(MI->getOperand(1)),
                      MCOperand::createImm(1)});
    return;
  case C33::VLDQ:
    return expandVectorMem(MI, C33::VQLD_RB, C33::VQLD_SP);
  case C33::FLDD:
  case C33::VLDD:
    return expandVectorMem(MI, C33::VDLD_RB, C33::VDLD_SP);
  case C33::FLDS:
  case C33::VLDW:
    return expandVectorMem(MI, C33::VWLD_RB, C33::VWLD_SP);
  case C33::VSTQ:
    return expandVectorMem(MI, C33::VQST_RB, C33::VQST_SP);
  case C33::FSTD:
  case C33::VSTD:
    return expandVectorMem(MI, C33::VDST_RB, C33::VDST_SP);
  case C33::FSTS:
  case C33::VSTW:
    return expandVectorMem(MI, C33::VWST_RB, C33::VWST_SP);
  case C33::VZERO:
  case C33::VONES: {
    MCOperand V = MCOperand::createReg(MI->getOperand(0).getReg());
    emit(MI->getOpcode() == C33::VZERO ? C33::VXOR : C33::VCEQB, {V, V, V});
    return;
  }
  case C33::LDPAIR:
    return expandPairMem(MI, /*IsStore=*/false);
  case C33::STPAIR:
    return expandPairMem(MI, /*IsStore=*/true);
  case C33::LLSC_CMP_SWAP32:
  case C33::LLSC_CMP_SWAP64:
  case C33::LLSC_SWAP64:
  case C33::LLSC_SWAP32:
    return expandLLSC(MI);
  case C33::ADDrx:
    expandImm6(C33::ADDri, MI->getOperand(0).getReg(),
               MI->getOperand(2).getImm(), false);
    return;
  case C33::SUBrx:
    expandImm6(C33::SUBri, MI->getOperand(0).getReg(),
               MI->getOperand(2).getImm(), false);
    return;
  case C33::ANDrx:
    expandImm6(C33::ANDri, MI->getOperand(0).getReg(),
               MI->getOperand(2).getImm(), true);
    return;
  case C33::ORrx:
    expandImm6(C33::ORri, MI->getOperand(0).getReg(),
               MI->getOperand(2).getImm(), true);
    return;
  case C33::XORrx:
    expandImm6(C33::XORri, MI->getOperand(0).getReg(),
               MI->getOperand(2).getImm(), true);
    return;
  case C33::CMPrx:
    expandImm6(C33::CMPri, MI->getOperand(0).getReg(),
               MI->getOperand(1).getImm(), true);
    return;
  case C33::LDB:
    return expandMem(MI, C33::LDB_RB, C33::LDB_SP, 1);
  case C33::LDUB:
    return expandMem(MI, C33::LDUB_RB, C33::LDUB_SP, 1);
  case C33::LDH:
    return expandMem(MI, C33::LDH_RB, C33::LDH_SP, 2);
  case C33::LDUH:
    return expandMem(MI, C33::LDUH_RB, C33::LDUH_SP, 2);
  case C33::LDW:
    return expandMem(MI, C33::LDW_RB, C33::LDW_SP, 4);
  case C33::STB:
    return expandMem(MI, C33::STB_RB, C33::STB_SP, 1);
  case C33::STH:
    return expandMem(MI, C33::STH_RB, C33::STH_SP, 2);
  case C33::STW:
    return expandMem(MI, C33::STW_RB, C33::STW_SP, 4);
  case C33::FRAMEADDR:
    return expandFrameAddr(MI);
  case C33::Bcc:
    emit(branchOpcode(MI->getOperand(1).getImm()),
         {lowerOperand(MI->getOperand(0))});
    return;
  case C33::CALLsym:
    emit(C33::CALL, {lowerOperand(MI->getOperand(0))});
    return;
  case C33::TAILJMP:
    emit(C33::JP, {lowerOperand(MI->getOperand(0))});
    return;
  case C33::TAILJMPr:
    emit(C33::JPr, {MCOperand::createReg(MI->getOperand(0).getReg())});
    return;
  case C33::ATOMIC_CMP_SWAP32:
  case C33::ATOMIC_SWAP32:
  case C33::ATOMIC_LOAD64:
  case C33::ATOMIC_CMP_SWAP64:
  case C33::ATOMIC_SWAP64:
    return expandMaskedAtomic(MI);
  case C33::MUL:
  case C33::MULHS:
  case C33::MULHU: {
    unsigned Mlt = MI->getOpcode() == C33::MULHU ? C33::MLTUW : C33::MLTW;
    MCRegister Half = MI->getOpcode() == C33::MUL ? C33::ALR : C33::AHR;
    emit(Mlt, {MCOperand::createReg(MI->getOperand(1).getReg()),
               MCOperand::createReg(MI->getOperand(2).getReg())});
    emit(C33::LDsr, {MCOperand::createReg(MI->getOperand(0).getReg()),
                     MCOperand::createReg(Half)});
    return;
  }
  case C33::MULLHS:
  case C33::MULLHU:
    emit(MI->getOpcode() == C33::MULLHU ? C33::MLTUW : C33::MLTW,
         {MCOperand::createReg(MI->getOperand(2).getReg()),
          MCOperand::createReg(MI->getOperand(3).getReg())});
    emit(C33::LDsr, {MCOperand::createReg(MI->getOperand(0).getReg()),
                     MCOperand::createReg(C33::ALR)});
    emit(C33::LDsr, {MCOperand::createReg(MI->getOperand(1).getReg()),
                     MCOperand::createReg(C33::AHR)});
    return;
  default:
    break;
  }

  MCInst I;
  lowerToMCInst(MI, I);
  EmitToStreamer(*OutStreamer, I);
  if (MI->isBundledWithSucc())
    emitInstruction(&*std::next(MI->getIterator()));
}

bool C33AsmPrinter::PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                                    const char *ExtraCode, raw_ostream &O) {
  // %R0 is the high word of a 64-bit operand, an operand modifier of GCC.
  bool HighWord = ExtraCode && ExtraCode[0] == 'R' && !ExtraCode[1];
  if (ExtraCode && ExtraCode[0] && !HighWord)
    return AsmPrinter::PrintAsmOperand(MI, OpNo, ExtraCode, O);
  const TargetRegisterInfo *TRI = MF->getSubtarget().getRegisterInfo();
  const MachineOperand &MO = MI->getOperand(OpNo);
  switch (MO.getType()) {
  case MachineOperand::MO_Register: {
    MCRegister Reg = MO.getReg();
    if (MCRegister Lo = TRI->getSubReg(Reg, C33::sub_lo))
      Reg = HighWord ? TRI->getSubReg(Reg, C33::sub_hi) : Lo;
    else if (HighWord)
      return true;
    O << '%' << C33InstPrinter::getRegisterName(Reg);
  }
    return false;
  case MachineOperand::MO_Immediate:
    O << MO.getImm();
    return false;
  default:
    return true;
  }
}

// An "m" operand: [%rb] when the displacement is zero.
bool C33AsmPrinter::PrintAsmMemoryOperand(const MachineInstr *MI,
                                          unsigned OpNo, const char *ExtraCode,
                                          raw_ostream &O) {
  const MachineOperand &Base = MI->getOperand(OpNo);
  const MachineOperand &Off = MI->getOperand(OpNo + 1);
  if (!Base.isReg() || !Off.isImm() || Off.getImm() != 0)
    return true;
  O << "[%" << C33InstPrinter::getRegisterName(Base.getReg()) << ']';
  return false;
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void
LLVMInitializeC33AsmPrinter() {
  RegisterAsmPrinter<C33AsmPrinter> X(getTheC33Target());
}
