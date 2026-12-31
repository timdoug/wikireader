//===-- C33ISelLowering.cpp - C33 DAG lowering ----------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C33ISelLowering.h"
#include "C33InstrInfo.h"
#include "C33MachineFunctionInfo.h"
#include "C33SelectionDAGInfo.h"
#include "C33Subtarget.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/CodeGen/CallingConvLower.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineLoopInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/SelectionDAGNodes.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Target/TargetMachine.h"

using namespace llvm;

#define DEBUG_TYPE "c33-lower"

#define GET_CALLING_CONV_IMPL
#include "C33GenCallingConv.inc"

Register C33TargetLowering::getExceptionPointerRegister(const Constant *) const {
  return C33::R4;
}

Register C33TargetLowering::getExceptionSelectorRegister(const Constant *) const {
  return C33::R5;
}

C33TargetLowering::C33TargetLowering(const TargetMachine &TM,
                                     const C33Subtarget &STI)
    : TargetLowering(TM, STI), Subtarget(STI) {
  addRegisterClass(MVT::i32, &C33::GPRRegClass);
  if (STI.hasMMU()) {
    // Account for the GPR pressure of LL/SC pairs without legalizing
    // general i64 arithmetic or routing it through an FP class.
    addRegisterClass(MVT::Untyped, &C33::GPRPairRegClass);
    addRegisterClass(MVT::f32, &C33::FPRRegClass);
    addRegisterClass(MVT::f64, &C33::DPRRegClass);
  }
  if (STI.hasMMU())
    for (MVT VT : {MVT::v16i8, MVT::v8i16, MVT::v4i32, MVT::v4f32})
      addRegisterClass(VT, &C33::VRRegClass);
  computeRegisterProperties(STI.getRegisterInfo());

  setStackPointerRegisterToSaveRestore(C33::SP);
  setBooleanContents(ZeroOrOneBooleanContent);
  setMinFunctionAlignment(Align(2));
  setPrefFunctionAlignment(Align(2));
  setMinStackArgumentAlignment(Align(4));

  for (unsigned Op : {ISD::GlobalAddress, ISD::ExternalSymbol,
                      ISD::BlockAddress, ISD::JumpTable, ISD::ConstantPool,
                      ISD::GlobalTLSAddress})
    setOperationAction(Op, MVT::i32, Custom);
  setOperationAction(ISD::INTRINSIC_WO_CHAIN, MVT::Other, Custom);

  setOperationAction(ISD::BR_CC, MVT::i32, Custom);
  setOperationAction(ISD::BRCOND, MVT::Other, Expand);
  setOperationAction(ISD::BR_JT, MVT::Other, Expand);
  setOperationAction(ISD::SETCC, MVT::i32, Expand);
  setOperationAction(ISD::SELECT, MVT::i32, Expand);
  setOperationAction(ISD::SELECT_CC, MVT::i32, Custom);

  // The PE core divides through libgcc's (compiler-rt's) routines.
  for (unsigned Op : {ISD::SDIV, ISD::UDIV, ISD::SREM, ISD::UREM,
                      ISD::SDIVREM, ISD::UDIVREM})
    setOperationAction(Op, MVT::i32, Expand);
  // One multiplication gives both halves in %ahr:%alr.
  setOperationAction(ISD::SMUL_LOHI, MVT::i32, Legal);
  setOperationAction(ISD::UMUL_LOHI, MVT::i32, Legal);
  // add/adc and sub/sbc carry chains for 64-bit arithmetic.
  for (unsigned Op : {ISD::ADDC, ISD::ADDE, ISD::SUBC, ISD::SUBE})
    setOperationAction(Op, MVT::i32, Legal);

  if (STI.hasMMU()) {
    // divremu.w gives the quotient and the remainder.
    setOperationAction(ISD::UDIVREM, MVT::i32, Legal);

    for (MVT VT : {MVT::f32, MVT::f64}) {
      setIndexedLoadAction(ISD::POST_INC, VT, Legal);
      setIndexedStoreAction(ISD::POST_INC, VT, Legal);
      for (unsigned Op : {ISD::ConstantFP, ISD::BITCAST, ISD::FNEG, ISD::FABS,
                          ISD::FCOPYSIGN, ISD::BR_CC, ISD::SELECT_CC})
        setOperationAction(Op, VT, Custom);
      for (unsigned Op :
           {ISD::SELECT, ISD::SETCC, ISD::FSQRT, ISD::FMA,
            ISD::FSIN, ISD::FCOS, ISD::FSINCOS, ISD::FPOW, ISD::FTAN,
            ISD::FMINNUM, ISD::FMAXNUM, ISD::FP16_TO_FP, ISD::FP_TO_FP16,
            ISD::BF16_TO_FP, ISD::FP_TO_BF16})
        setOperationAction(Op, VT, Expand);
      // Expand is a loop on the exponents of frexp in ExpandIRInsts, and the
      // exponent of an infinity is unspecified in C.
      setOperationAction(ISD::FREM, VT, LibCall);
      // The flags of fcmp have a branch for every condition but these.
      for (ISD::CondCode CC : {ISD::SETONE, ISD::SETUEQ, ISD::SETO,
                               ISD::SETUO})
        setCondCodeAction(CC, VT, Expand);
      for (MVT Mem : {MVT::f16, MVT::bf16, MVT::f32}) {
        setLoadExtAction(ISD::EXTLOAD, VT, Mem, Expand);
        setTruncStoreAction(VT, Mem, Expand);
      }
    }
    // A binary32 constant is one word (C33InstrInfo.td).
    setOperationAction(ISD::ConstantFP, MVT::f32, Legal);
    // Between binary64 and i64, as two words.
    setOperationAction(ISD::BITCAST, MVT::i64, Custom);
    setOperationAction(ISD::BITCAST, MVT::i32, Legal);
    // Unsigned binary32 conversions go through binary64, which holds every
    // u32 exactly, so the one rounding is the last step.
    setOperationAction(ISD::UINT_TO_FP, MVT::i32, Custom);
    setOperationAction(ISD::FP_TO_UINT, MVT::i32, Custom);
  }

  for (unsigned Op : {ISD::CTPOP, ISD::SHL_PARTS,
                      ISD::SRA_PARTS, ISD::SRL_PARTS})
    setOperationAction(Op, MVT::i32, Expand);
  for (unsigned Op : {ISD::CTLZ, ISD::CTTZ})
    setOperationAction(Op, MVT::i32, STI.hasMMU() ? Legal : Expand);
  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i1, Expand);

  setOperationAction(ISD::DYNAMIC_STACKALLOC, MVT::i32, Expand);
  setOperationAction(ISD::STACKSAVE, MVT::Other, Expand);
  setOperationAction(ISD::STACKRESTORE, MVT::Other, Expand);

  setOperationAction(ISD::VASTART, MVT::Other, Custom);
  setOperationAction(ISD::RETURNADDR, MVT::i32, Custom);
  setOperationAction(ISD::FRAMEADDR, MVT::i32, Custom);
  setOperationAction(ISD::VAARG, MVT::Other, Expand);
  setOperationAction(ISD::VACOPY, MVT::Other, Expand);
  setOperationAction(ISD::VAEND, MVT::Other, Expand);

  for (MVT VT : MVT::integer_valuetypes()) {
    setLoadExtAction(ISD::EXTLOAD, VT, MVT::i1, Promote);
    setLoadExtAction(ISD::ZEXTLOAD, VT, MVT::i1, Promote);
    setLoadExtAction(ISD::SEXTLOAD, VT, MVT::i1, Promote);
  }

  // Atomics of eight bytes or less are inline: compare-and-swap and exchange
  // mask interrupts (ATOMIC_CMP_SWAP32, ATOMIC_SWAP32), narrower ones are
  // masked into a word, other read-modify-writes become compare-and-swap
  // loops, and loads, stores and fences on the single core are plain, except
  // that an eight-byte load masks interrupts and an eight-byte store is an
  // exchange.  Wider ones, and those below their natural alignment, call
  // libatomic. The extended core, which can be one of several, loops on ll.w
  // and sc.w or ll.d and sc.d instead, with fences for the ordering.
  setMaxAtomicSizeInBitsSupported(64);
  for (unsigned Op :
       {ISD::ATOMIC_LOAD, ISD::ATOMIC_SWAP, ISD::ATOMIC_CMP_SWAP})
    setOperationAction(Op, MVT::i64, Custom);

  // FDPIC text is free of absolute addresses, and a jump table is a list
  // of them.
  if (STI.isFDPIC())
    setMinimumJumpTableEntries(UINT_MAX);
  setMinCmpXchgSizeInBits(32);
  setOperationAction(ISD::ATOMIC_FENCE, MVT::Other, Custom);

  // [%rb]+ loads and stores: the base moves on by the access size.
  for (MVT VT : {MVT::i8, MVT::i16, MVT::i32}) {
    setIndexedLoadAction(ISD::POST_INC, VT, Legal);
    setIndexedStoreAction(ISD::POST_INC, VT, Legal);
  }

  if (STI.hasMMU())
    setVectorActions();
}

bool C33TargetLowering::hasVectors() const { return Subtarget.hasMMU(); }

//===----------------------------------------------------------------------===//
// Calling convention
//===----------------------------------------------------------------------===//

static const MCPhysReg ArgRegs[] = {C33::R6,  C33::R7,  C33::R8, C33::R9,
                                    C33::R10, C33::R11, C33::R12};
static constexpr unsigned NumArgSlots = 4; // %r6-%r9

// The first of %r6-%r9 not yet taken.
static unsigned firstFreeArgSlot(CCState &State) {
  return State.getFirstUnallocated(ArrayRef(ArgRegs, NumArgSlots));
}

// Assign one argument's parts, which arrive together: in consecutive
// registers from the first free argument register, possibly running past
// %r9, or all on the stack.  An argument is never split between the two.
static void assignArgument(CCState &State, ArrayRef<CCValAssign> Parts,
                           Type *OrigTy, bool IsVarArg) {
  unsigned Slot = firstFreeArgSlot(State);
  // Clang never splits an argument into more than four words. A larger vector,
  // from IR that an optimization pass wrote, goes on the stack.
  bool OnStack = IsVarArg || Slot >= NumArgSlots ||
                 Slot + Parts.size() > std::size(ArgRegs);
  // A double that would start in %r9 goes on the stack and leaves %r9 for
  // the next argument (gcc 3.3.2's function_arg).
  bool IsDouble = OrigTy && OrigTy->isDoubleTy() && Parts.size() == 2;
  if (!OnStack && IsDouble && Slot == NumArgSlots - 1)
    OnStack = true;

  for (unsigned I = 0, E = Parts.size(); I != E; ++I) {
    const CCValAssign &P = Parts[I];
    if (OnStack) {
      unsigned Offset = State.AllocateStack(4, Align(4));
      State.addLoc(CCValAssign::getMem(P.getValNo(), P.getValVT(), Offset,
                                       P.getLocVT(), P.getLocInfo()));
      continue;
    }
    MCPhysReg Reg = ArgRegs[Slot + I];
    State.AllocateReg(Reg);
    State.addLoc(CCValAssign::getReg(P.getValNo(), P.getValVT(), Reg,
                                     P.getLocVT(), P.getLocInfo()));
  }
  // An argument that ran past %r9 took every argument register.
  if (!OnStack && Slot + Parts.size() > NumArgSlots)
    for (unsigned I = 0; I != NumArgSlots; ++I)
      State.AllocateReg(ArgRegs[I]);
}

static bool CC_C33(unsigned ValNo, MVT ValVT, MVT LocVT,
                   CCValAssign::LocInfo LocInfo, ISD::ArgFlagsTy ArgFlags,
                   Type *OrigTy, CCState &State) {
  // A record GCC gives BLKmode is copied to the stack, outside the argument
  // registers.
  if (ArgFlags.isByVal()) {
    State.HandleByVal(ValNo, ValVT, LocVT, LocInfo, 4, Align(4), ArgFlags);
    return false;
  }

  // Only the extended core has legal scalar FP register types. S and D
  // share the same eight argument slots, independent of the GPR cursor.
  if (LocVT == MVT::f32 || LocVT == MVT::f64) {
    static const MCPhysReg Single[] = {C33::S0, C33::S1, C33::S2, C33::S3,
                                       C33::S4, C33::S5, C33::S6, C33::S7};
    static const MCPhysReg Double[] = {C33::D0, C33::D1, C33::D2, C33::D3,
                                       C33::D4, C33::D5, C33::D6, C33::D7};
    if (!ArgFlags.isVarArg()) {
      MCRegister Reg = State.AllocateReg(LocVT == MVT::f32
                                             ? ArrayRef(Single)
                                             : ArrayRef(Double));
      if (Reg) {
        State.addLoc(CCValAssign::getReg(ValNo, ValVT, Reg, LocVT, LocInfo));
        return false;
      }
    }
    unsigned Offset = State.AllocateStack(LocVT.getStoreSize(), Align(4));
    State.addLoc(CCValAssign::getMem(ValNo, ValVT, Offset, LocVT, LocInfo));
    return false;
  }

  if (LocVT == MVT::i1 || LocVT == MVT::i8 || LocVT == MVT::i16) {
    LocVT = MVT::i32;
    LocInfo = ArgFlags.isSExt()   ? CCValAssign::SExt
              : ArgFlags.isZExt() ? CCValAssign::ZExt
                                  : CCValAssign::AExt;
  }
  if (LocVT != MVT::i32)
    return true;

  SmallVectorImpl<CCValAssign> &Pending = State.getPendingLocs();
  if (ArgFlags.isSplit() || !Pending.empty()) {
    Pending.push_back(CCValAssign::getPending(ValNo, ValVT, LocVT, LocInfo));
    if (!ArgFlags.isSplitEnd())
      return false;
    assignArgument(State, Pending, OrigTy, ArgFlags.isVarArg());
    Pending.clear();
    return false;
  }

  CCValAssign One = CCValAssign::getPending(ValNo, ValVT, LocVT, LocInfo);
  assignArgument(State, One, OrigTy, ArgFlags.isVarArg());
  return false;
}

SDValue C33TargetLowering::LowerFormalArguments(
    SDValue Chain, CallingConv::ID CallConv, bool IsVarArg,
    const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &DL,
    SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const {
  MachineFunction &MF = DAG.getMachineFunction();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  MachineRegisterInfo &RegInfo = MF.getRegInfo();
  C33MachineFunctionInfo *FuncInfo = MF.getInfo<C33MachineFunctionInfo>();

  // In GCC's convention a variadic function's last named parameter counts
  // as anonymous (TARGET_STRICT_ARGUMENT_NAMING is false), so it is on the
  // stack too.
  SmallVector<ISD::InputArg, 16> Args(Ins.begin(), Ins.end());
  if (IsVarArg && !MF.getFunction().arg_empty()) {
    unsigned Last = MF.getFunction().arg_size() - 1;
    for (ISD::InputArg &A : Args)
      if (A.OrigArgIndex == Last)
        A.Flags.setVarArg();
  }

  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeFormalArguments(Args, CC_C33);

  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    CCValAssign &VA = ArgLocs[I];
    MVT LocVT = VA.getLocVT();
    SDValue Val;
    if (VA.isRegLoc()) {
      Register VReg = RegInfo.createVirtualRegister(getRegClassFor(LocVT));
      RegInfo.addLiveIn(VA.getLocReg(), VReg);
      Val = DAG.getCopyFromReg(Chain, DL, VReg, LocVT);
    } else if (Ins[I].Flags.isByVal()) {
      // The copy is the argument: its address.
      int FI = MFI.CreateFixedObject(Ins[I].Flags.getByValSize(),
                                     VA.getLocMemOffset(), true);
      InVals.push_back(DAG.getFrameIndex(FI, MVT::i32));
      continue;
    } else {
      int FI = MFI.CreateFixedObject(LocVT.getStoreSize(), VA.getLocMemOffset(),
                                     true);
      Val = DAG.getLoad(LocVT, DL, Chain, DAG.getFrameIndex(FI, MVT::i32),
                        MachinePointerInfo::getFixedStack(MF, FI));
    }
    if (VA.getLocInfo() == CCValAssign::SExt)
      Val = DAG.getNode(ISD::AssertSext, DL, MVT::i32, Val,
                        DAG.getValueType(VA.getValVT()));
    else if (VA.getLocInfo() == CCValAssign::ZExt)
      Val = DAG.getNode(ISD::AssertZext, DL, MVT::i32, Val,
                        DAG.getValueType(VA.getValVT()));
    if (VA.getLocInfo() != CCValAssign::Full)
      Val = DAG.getNode(ISD::TRUNCATE, DL, VA.getValVT(), Val);
    InVals.push_back(Val);
  }

  // FDPIC: copy %r15, the module's data pointer, for the function's own
  // data accesses; a call to another module changes %r15.
  if (Subtarget.isFDPIC()) {
    Register DP = RegInfo.createVirtualRegister(&C33::GPRRegClass);
    RegInfo.addLiveIn(C33::R15, DP);
    FuncInfo->setFDPICReg(DP);
  }

  // Every anonymous argument is on the stack, after the named ones.
  if (IsVarArg)
    FuncInfo->setVarArgsFrameIndex(
        MFI.CreateFixedObject(4, CCInfo.getStackSize(), true));

  // The hidden result pointer comes back in %r4.
  for (unsigned I = 0, E = Ins.size(); I != E; ++I) {
    if (!Ins[I].Flags.isSRet())
      continue;
    Register Reg = RegInfo.createVirtualRegister(&C33::GPRRegClass);
    FuncInfo->setSRetReturnReg(Reg);
    SDValue Copy = DAG.getCopyToReg(DAG.getEntryNode(), DL, Reg, InVals[I]);
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Copy, Chain);
    break;
  }
  return Chain;
}

// Is the symbol bound within the module, at an address known relative to
// __dp? A declaration is, if it is hidden. The address of an undefined
// weak symbol is 0, which is not a distance from __dp. The linker makes neither
// copy relocations nor canonical .plt entries, so the dso_local
// default of a non-PIC compile is not taken for other declarations.
static bool isLocalToModule(const GlobalValue *GV) {
  if (!GV->isDSOLocal() || GV->hasExternalWeakLinkage())
    return false;
  return !GV->isDeclarationForLinker() || !GV->hasDefaultVisibility();
}

SDValue C33TargetLowering::LowerCall(TargetLowering::CallLoweringInfo &CLI,
                                     SmallVectorImpl<SDValue> &InVals) const {
  SelectionDAG &DAG = CLI.DAG;
  SDLoc &DL = CLI.DL;
  SmallVectorImpl<ISD::OutputArg> &Outs = CLI.Outs;
  SmallVectorImpl<SDValue> &OutVals = CLI.OutVals;
  SmallVectorImpl<ISD::InputArg> &Ins = CLI.Ins;
  SDValue Chain = CLI.Chain;
  SDValue Callee = CLI.Callee;
  MachineFunction &MF = DAG.getMachineFunction();
  CLI.IsTailCall = false;

  // The last named argument of a variadic call goes on the stack with the
  // anonymous ones (LowerFormalArguments).
  if (CLI.IsVarArg && CLI.NumFixedArgs)
    for (ISD::OutputArg &A : Outs)
      if (A.OrigArgIndex == CLI.NumFixedArgs - 1)
        A.Flags.setVarArg();

  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CLI.CallConv, CLI.IsVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeCallOperands(Outs, CC_C33);
  unsigned NumBytes = CCInfo.getStackSize();

  Chain = DAG.getCALLSEQ_START(Chain, NumBytes, 0, DL);

  SmallVector<std::pair<Register, SDValue>, 8> RegsToPass;
  SmallVector<SDValue, 8> MemOpChains;
  SDValue StackPtr;
  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    CCValAssign &VA = ArgLocs[I];
    SDValue Arg = OutVals[I];
    ISD::ArgFlagsTy Flags = Outs[I].Flags;

    switch (VA.getLocInfo()) {
    case CCValAssign::Full:
      break;
    case CCValAssign::SExt:
      Arg = DAG.getNode(ISD::SIGN_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    case CCValAssign::ZExt:
      Arg = DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    case CCValAssign::AExt:
      Arg = DAG.getNode(ISD::ANY_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    default:
      llvm_unreachable("unknown argument extension");
    }

    if (VA.isRegLoc()) {
      RegsToPass.push_back({VA.getLocReg(), Arg});
      continue;
    }

    if (!StackPtr.getNode())
      StackPtr = DAG.getCopyFromReg(Chain, DL, C33::SP, MVT::i32);
    SDValue Addr = DAG.getNode(ISD::ADD, DL, MVT::i32, StackPtr,
                               DAG.getIntPtrConstant(VA.getLocMemOffset(), DL));
    if (Flags.isByVal()) {
      SDValue Size = DAG.getConstant(Flags.getByValSize(), DL, MVT::i32);
      Align A = Flags.getNonZeroByValAlign();
      MemOpChains.push_back(DAG.getMemcpy(
          Chain, DL, Addr, Arg, Size, A, A, /*isVolatile=*/false,
          /*AlwaysInline=*/false, /*CI=*/nullptr, std::nullopt,
          MachinePointerInfo(), MachinePointerInfo()));
    } else {
      MemOpChains.push_back(
          DAG.getStore(Chain, DL, Arg, Addr, MachinePointerInfo()));
    }
  }
  if (!MemOpChains.empty())
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other, MemOpChains);

  // FDPIC: a function pointer is a descriptor, {entry point, the callee's
  // %r15}; the second goes into %r15 with the arguments.
  bool FDPIC = Subtarget.isFDPIC();
  if (FDPIC && !isa<GlobalAddressSDNode>(Callee) &&
      !isa<ExternalSymbolSDNode>(Callee)) {
    SDValue Desc = Callee;
    SDValue DPAddr = DAG.getNode(ISD::ADD, DL, MVT::i32, Desc,
                                 DAG.getConstant(4, DL, MVT::i32));
    SDValue CalleeDP =
        DAG.getLoad(MVT::i32, DL, Chain, DPAddr, MachinePointerInfo());
    Callee = DAG.getLoad(MVT::i32, DL, Chain, Desc, MachinePointerInfo());
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other,
                        CalleeDP.getValue(1), Callee.getValue(1));
    RegsToPass.push_back({C33::R15, CalleeDP});
  } else if (FDPIC) {
    // A direct call may reach a .plt entry, which reads the caller's %r15.
    // The restore after the previous call belongs to its chain, which a
    // call lowered for a value alone (__tls_get_addr) leaves unused, so
    // %r15 is set here too; the copies that repeat are removed later.
    RegsToPass.push_back({C33::R15, getFDPICValue(DAG, DL)});
  }

  SDValue Glue;
  for (auto &[Reg, Val] : RegsToPass) {
    Chain = DAG.getCopyToReg(Chain, DL, Reg, Val, Glue);
    Glue = Chain.getValue(1);
  }

  if (auto *G = dyn_cast<GlobalAddressSDNode>(Callee)) {
    Callee = DAG.getTargetGlobalAddress(G->getGlobal(), DL, MVT::i32,
                                        G->getOffset());
  } else if (auto *S = dyn_cast<ExternalSymbolSDNode>(Callee)) {
    Callee = DAG.getTargetExternalSymbol(S->getSymbol(), MVT::i32);
  }

  SmallVector<SDValue, 12> Ops = {Chain, Callee};
  for (auto &[Reg, Val] : RegsToPass)
    Ops.push_back(DAG.getRegister(Reg, Val.getValueType()));
  const TargetRegisterInfo *TRI = Subtarget.getRegisterInfo();
  const uint32_t *Mask = TRI->getCallPreservedMask(MF, CLI.CallConv);
  // C33 Linux ELF: a function of this module returns %r15 as it was, or
  // holding __dp, the value that a caller in this module can rely on. Any
  // other callee can change it, and then this function saves it.
  if (Subtarget.isLinuxELF())
    if (auto *G = dyn_cast<GlobalAddressSDNode>(Callee))
      if (isLocalToModule(G->getGlobal()))
        Mask = Subtarget.getRegisterInfo()->getLocalCallPreservedMask();
  Ops.push_back(DAG.getRegisterMask(Mask));
  if (Glue.getNode())
    Ops.push_back(Glue);

  Chain = DAG.getNode(C33ISD::CALL, DL, DAG.getVTList(MVT::Other, MVT::Glue),
                      Ops);
  Glue = Chain.getValue(1);
  Chain = DAG.getCALLSEQ_END(Chain, NumBytes, 0, Glue, DL);
  Glue = Chain.getValue(1);

  SmallVector<CCValAssign, 4> RetLocs;
  CCState RetInfo(CLI.CallConv, CLI.IsVarArg, MF, RetLocs, *DAG.getContext());
  RetInfo.AnalyzeCallResult(Ins, RetCC_C33);
  for (CCValAssign &VA : RetLocs) {
    SDValue Val =
        DAG.getCopyFromReg(Chain, DL, VA.getLocReg(), VA.getLocVT(), Glue);
    Chain = Val.getValue(1);
    Glue = Val.getValue(2);
    if (VA.getLocInfo() != CCValAssign::Full)
      Val = DAG.getNode(ISD::TRUNCATE, DL, VA.getValVT(), Val);
    InVals.push_back(Val);
  }
  // FDPIC: the callee may have been another module's, with its own %r15.
  // Put this module's back, for the next call and for a caller in this
  // module, which expects it unchanged.
  if (FDPIC)
    Chain = DAG.getCopyToReg(Chain, DL, C33::R15, getFDPICValue(DAG, DL));
  return Chain;
}

// The data pointer. In C33 Linux ELF, finalizeLowering computes it at the
// entry of a function that uses it.
SDValue C33TargetLowering::getFDPICValue(SelectionDAG &DAG,
                                         const SDLoc &DL) const {
  MachineFunction &MF = DAG.getMachineFunction();
  auto *FuncInfo = MF.getInfo<C33MachineFunctionInfo>();
  if (Subtarget.isLinuxELF() && !FuncInfo->getFDPICReg())
    FuncInfo->setFDPICReg(
        MF.getRegInfo().createVirtualRegister(&C33::GPRRegClass));
  Register DP = FuncInfo->getFDPICReg();
  return DAG.getCopyFromReg(DAG.getEntryNode(), DL, DP, MVT::i32);
}

bool C33TargetLowering::CanLowerReturn(
    CallingConv::ID CallConv, MachineFunction &MF, bool IsVarArg,
    const SmallVectorImpl<ISD::OutputArg> &Outs, LLVMContext &Context,
    const Type *RetTy) const {
  SmallVector<CCValAssign, 4> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, RVLocs, Context);
  return CCInfo.CheckReturn(Outs, RetCC_C33);
}

SDValue
C33TargetLowering::LowerReturn(SDValue Chain, CallingConv::ID CallConv,
                               bool IsVarArg,
                               const SmallVectorImpl<ISD::OutputArg> &Outs,
                               const SmallVectorImpl<SDValue> &OutVals,
                               const SDLoc &DL, SelectionDAG &DAG) const {
  MachineFunction &MF = DAG.getMachineFunction();
  SmallVector<CCValAssign, 4> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, RVLocs, *DAG.getContext());
  CCInfo.AnalyzeReturn(Outs, RetCC_C33);

  SDValue Glue;
  SmallVector<SDValue, 4> Ops = {Chain};
  for (unsigned I = 0, E = RVLocs.size(); I != E; ++I) {
    CCValAssign &VA = RVLocs[I];
    SDValue Val = OutVals[I];
    if (VA.getLocInfo() == CCValAssign::SExt)
      Val = DAG.getNode(ISD::SIGN_EXTEND, DL, MVT::i32, Val);
    else if (VA.getLocInfo() == CCValAssign::ZExt)
      Val = DAG.getNode(ISD::ZERO_EXTEND, DL, MVT::i32, Val);
    else if (VA.getLocInfo() == CCValAssign::AExt)
      Val = DAG.getNode(ISD::ANY_EXTEND, DL, MVT::i32, Val);
    Chain = DAG.getCopyToReg(Chain, DL, VA.getLocReg(), Val, Glue);
    Glue = Chain.getValue(1);
    Ops.push_back(DAG.getRegister(VA.getLocReg(), VA.getLocVT()));
  }

  // A function with a hidden result pointer returns it in %r4.
  if (Register SRet = MF.getInfo<C33MachineFunctionInfo>()->getSRetReturnReg()) {
    SDValue Val = DAG.getCopyFromReg(Chain, DL, SRet, MVT::i32);
    Chain = DAG.getCopyToReg(Chain, DL, C33::R4, Val, Glue);
    Glue = Chain.getValue(1);
    Ops.push_back(DAG.getRegister(C33::R4, MVT::i32));
  }

  Ops[0] = Chain;
  if (Glue.getNode())
    Ops.push_back(Glue);
  return DAG.getNode(C33ISD::RET_GLUE, DL, MVT::Other, Ops);
}

//===----------------------------------------------------------------------===//
// Custom lowering
//===----------------------------------------------------------------------===//

SDValue C33TargetLowering::LowerOperation(SDValue Op, SelectionDAG &DAG) const {
  if (Op.getValueType().isVector() ||
      (Op.getNumOperands() && Op.getOperand(0).getValueType().isVector()) ||
      (Op.getOpcode() == ISD::STORE &&
       Op.getOperand(1).getValueType().isVector()))
    return lowerVectorOperation(Op, DAG);
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress:
  case ISD::ExternalSymbol:
  case ISD::BlockAddress:
  case ISD::JumpTable:
  case ISD::ConstantPool:
    return lowerAddress(Op, DAG);
  case ISD::ConstantFP: {
    SDLoc DL(Op);
    APInt Bits = cast<ConstantFPSDNode>(Op)->getValueAPF().bitcastToAPInt();
    return DAG.getNode(C33ISD::BUILD_F64, DL, MVT::f64,
                       DAG.getConstant(Bits.trunc(32), DL, MVT::i32),
                       DAG.getConstant(Bits.lshr(32).trunc(32), DL, MVT::i32));
  }
  case ISD::BITCAST:
    return lowerBITCAST(Op, DAG);
  case ISD::FNEG:
  case ISD::FABS:
  case ISD::FCOPYSIGN:
    return lowerFPSignOp(Op, DAG);
  case ISD::UINT_TO_FP:
    if (Op.getValueType() == MVT::f64)
      return Op;
    return DAG.getNode(
        ISD::FP_ROUND, SDLoc(Op), MVT::f32,
        DAG.getNode(ISD::UINT_TO_FP, SDLoc(Op), MVT::f64, Op.getOperand(0)),
        DAG.getIntPtrConstant(0, SDLoc(Op), /*isTarget=*/true));
  case ISD::FP_TO_UINT:
    if (Op.getOperand(0).getValueType() == MVT::f64)
      return Op;
    return DAG.getNode(
        ISD::FP_TO_UINT, SDLoc(Op), MVT::i32,
        DAG.getNode(ISD::FP_EXTEND, SDLoc(Op), MVT::f64, Op.getOperand(0)));
  case ISD::BR_CC:
    return lowerBR_CC(Op, DAG);
  case ISD::SELECT_CC:
    return lowerSELECT_CC(Op, DAG);
  case ISD::VASTART:
    return lowerVASTART(Op, DAG);
  case ISD::RETURNADDR:
    return lowerRETURNADDR(Op, DAG);
  case ISD::FRAMEADDR:
    return lowerFRAMEADDR(Op, DAG);
  case ISD::GlobalTLSAddress:
    return lowerGlobalTLSAddress(Op, DAG);
  case ISD::INTRINSIC_WO_CHAIN:
    if (Op.getConstantOperandVal(0) == Intrinsic::thread_pointer)
      return getThreadPointer(DAG, SDLoc(Op));
    return SDValue();
  case ISD::ATOMIC_FENCE:
    if (Subtarget.hasMMU() &&
        Op.getConstantOperandVal(2) != SyncScope::SingleThread)
      return DAG.getNode(C33ISD::FENCE, SDLoc(Op), MVT::Other,
                         Op.getOperand(0));
    // One core: ordering the compiler is all a fence does.
    return DAG.getNode(ISD::MEMBARRIER, SDLoc(Op), MVT::Other,
                       Op.getOperand(0));
  default:
    llvm_unreachable("unexpected operation to lower");
  }
}

// An address.  Bare metal: absolute, ext sym@h, ext sym@m, ld.w %rd,sym@l.
// FDPIC: the module's own writable data at the data pointer plus its offset
// from __dp; anything else from a pool word in .data, which the loader
// relocates, holding the address or, for a function, its descriptor's.
SDValue C33TargetLowering::lowerAddress(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  if (Subtarget.isFDPIC())
    return lowerFDPICAddress(Op, DAG);
  if (Subtarget.isLinuxELF())
    return lowerELFAddress(Op, DAG);
  SDValue T;
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress: {
    auto *N = cast<GlobalAddressSDNode>(Op);
    T = DAG.getTargetGlobalAddress(N->getGlobal(), DL, MVT::i32,
                                   N->getOffset());
    break;
  }
  case ISD::ExternalSymbol:
    T = DAG.getTargetExternalSymbol(
        cast<ExternalSymbolSDNode>(Op)->getSymbol(), MVT::i32);
    break;
  case ISD::BlockAddress: {
    auto *N = cast<BlockAddressSDNode>(Op);
    T = DAG.getTargetBlockAddress(N->getBlockAddress(), MVT::i32,
                                  N->getOffset());
    break;
  }
  case ISD::JumpTable:
    T = DAG.getTargetJumpTable(cast<JumpTableSDNode>(Op)->getIndex(), MVT::i32);
    break;
  case ISD::ConstantPool: {
    auto *N = cast<ConstantPoolSDNode>(Op);
    T = DAG.getTargetConstantPool(N->getConstVal(), MVT::i32, N->getAlign(),
                                  N->getOffset());
    break;
  }
  default:
    llvm_unreachable("not an address");
  }
  return DAG.getNode(C33ISD::WRAPPER, DL, MVT::i32, T);
}

SDValue C33TargetLowering::lowerFDPICAddress(SDValue Op,
                                             SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue DP = getFDPICValue(DAG, DL);
  auto Pool = [&](SDValue T, bool Desc) {
    return DAG.getNode(C33ISD::POOL, DL, MVT::i32, DP, T,
                       DAG.getTargetConstant(Desc, DL, MVT::i32));
  };
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress: {
    auto *N = cast<GlobalAddressSDNode>(Op);
    const GlobalValue *GV = N->getGlobal();
    const GlobalObject *GO = GV->getAliaseeObject();
    if (GO && isa<Function>(GO)) {
      SDValue Desc = Pool(DAG.getTargetGlobalAddress(GV, DL, MVT::i32), true);
      if (N->getOffset())
        Desc = DAG.getNode(ISD::ADD, DL, MVT::i32, Desc,
                           DAG.getConstant(N->getOffset(), DL, MVT::i32));
      return Desc;
    }
    auto *Var = dyn_cast_or_null<GlobalVariable>(GO);
    if (Var && GV->isDSOLocal() && !Var->isConstant() &&
        !GV->isThreadLocal() && !GV->hasSection() &&
        Var->getCodeModel() != CodeModel::Large)
      return DAG.getNode(C33ISD::DPADDR, DL, MVT::i32, DP,
                         DAG.getTargetGlobalAddress(GV, DL, MVT::i32,
                                                    N->getOffset()));
    // The loader relocates a word whose value lies in a segment, so the
    // pool word holds the symbol alone and an offset, which may lie
    // outside the object, is added here.
    SDValue Addr = Pool(DAG.getTargetGlobalAddress(GV, DL, MVT::i32), false);
    if (N->getOffset())
      Addr = DAG.getNode(ISD::ADD, DL, MVT::i32, Addr,
                         DAG.getConstant(N->getOffset(), DL, MVT::i32));
    return Addr;
  }
  case ISD::ExternalSymbol:
    // A runtime routine taken as a pointer: its descriptor.
    return Pool(DAG.getTargetExternalSymbol(
                    cast<ExternalSymbolSDNode>(Op)->getSymbol(), MVT::i32),
                true);
  case ISD::BlockAddress: {
    auto *N = cast<BlockAddressSDNode>(Op);
    return Pool(DAG.getTargetBlockAddress(N->getBlockAddress(), MVT::i32,
                                          N->getOffset()),
                false);
  }
  case ISD::ConstantPool: {
    auto *N = cast<ConstantPoolSDNode>(Op);
    return Pool(DAG.getTargetConstantPool(N->getConstVal(), MVT::i32,
                                          N->getAlign(), N->getOffset()),
                false);
  }
  default:
    report_fatal_error("C33 FDPIC: unexpected address");
  }
}

// Writable data that [%dp] with two ext words reaches: GCC and this back end
// put a variable past the threshold, or of a size unknown here, in .ldata or
// .lbss (C33TargetObjectFile), and one in a named section can be
// anywhere.
static bool isNearData(const GlobalValue *GV, const DataLayout &DL) {
  auto *Var = dyn_cast_or_null<GlobalVariable>(GV->getAliaseeObject());
  if (!Var || Var->isConstant() || Var->hasSection() ||
      Var->getCodeModel() == CodeModel::Large ||
      !Var->getValueType()->isSized())
    return false;
  uint64_t Size = DL.getTypeAllocSize(Var->getValueType());
  return Size && Size <= C33::LargeDataThreshold;
}

// C33 Linux ELF: a symbol of the module is at a link-time offset from __dp,
// 26 bits for the writable data after it and 32 for anything else. The
// address of a symbol in another module, or of an undefined weak one, is in a
// pool word that ld.so fills in.
SDValue C33TargetLowering::lowerELFAddress(SDValue Op,
                                           SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue DP = getFDPICValue(DAG, DL);
  auto Far = [&](SDValue T) {
    return DAG.getNode(C33ISD::DPFAR, DL, MVT::i32, DP, T);
  };
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress: {
    auto *N = cast<GlobalAddressSDNode>(Op);
    const GlobalValue *GV = N->getGlobal();
    int64_t Off = N->getOffset();
    if (!isLocalToModule(GV)) {
      SDValue Addr = DAG.getNode(
          C33ISD::POOL, DL, MVT::i32, DP,
          DAG.getTargetGlobalAddress(GV, DL, MVT::i32),
          DAG.getTargetConstant(C33::POOL_ADDR, DL, MVT::i32));
      return Off ? DAG.getNode(ISD::ADD, DL, MVT::i32, Addr,
                               DAG.getConstant(Off, DL, MVT::i32))
                 : Addr;
    }
    if (!isNearData(GV, DAG.getDataLayout()))
      return Far(DAG.getTargetGlobalAddress(GV, DL, MVT::i32, Off));
    // An offset outside the object can be below __dp.
    auto *Var = cast<GlobalVariable>(GV->getAliaseeObject());
    uint64_t Size =
        GV == Var ? DAG.getDataLayout().getTypeAllocSize(Var->getValueType())
                  : TypeSize::getFixed(0);
    if (Off >= 0 && uint64_t(Off) <= Size)
      return DAG.getNode(C33ISD::DPADDR, DL, MVT::i32, DP,
                         DAG.getTargetGlobalAddress(GV, DL, MVT::i32, Off));
    return Far(DAG.getTargetGlobalAddress(GV, DL, MVT::i32, Off));
  }
  case ISD::ExternalSymbol:
    // A runtime routine taken as a pointer.
    return DAG.getNode(C33ISD::POOL, DL, MVT::i32, DP,
                       DAG.getTargetExternalSymbol(
                           cast<ExternalSymbolSDNode>(Op)->getSymbol(),
                           MVT::i32),
                       DAG.getTargetConstant(C33::POOL_ADDR, DL, MVT::i32));
  case ISD::BlockAddress: {
    auto *N = cast<BlockAddressSDNode>(Op);
    return Far(DAG.getTargetBlockAddress(N->getBlockAddress(), MVT::i32,
                                         N->getOffset()));
  }
  case ISD::JumpTable:
    return Far(DAG.getTargetJumpTable(cast<JumpTableSDNode>(Op)->getIndex(),
                                      MVT::i32));
  case ISD::ConstantPool: {
    auto *N = cast<ConstantPoolSDNode>(Op);
    return Far(DAG.getTargetConstantPool(N->getConstVal(), MVT::i32,
                                         N->getAlign(), N->getOffset()));
  }
  default:
    llvm_unreachable("not an address");
  }
}

// Compute the data pointer first in the entry block, if any instruction
// uses it. MachineSink moves it down.
void C33TargetLowering::finalizeLowering(MachineFunction &MF) const {
  if (Subtarget.isLinuxELF()) {
    Register DP = MF.getInfo<C33MachineFunctionInfo>()->getFDPICReg();
    if (DP && !MF.getRegInfo().use_nodbg_empty(DP)) {
      MachineBasicBlock &Entry = MF.front();
      BuildMI(Entry, Entry.begin(), DebugLoc(),
              Subtarget.getInstrInfo()->get(C33::GETDP), DP);
    }
  }
  TargetLowering::finalizeLowering(MF);
}

// The thread pointer, which the kernel stores in a word of A0 RAM at
// C33_TLS_SLOT_ADDRESS (the kernel's <asm/tls.h>).  A thread's own value
// does not change while it runs.
SDValue C33TargetLowering::getThreadPointer(SelectionDAG &DAG,
                                            const SDLoc &DL) const {
  // The extended core has a register for it.
  if (Subtarget.hasMMU())
    return DAG.getNode(C33ISD::THREAD_POINTER, DL, MVT::i32);
  return DAG.getLoad(MVT::i32, DL, DAG.getEntryNode(),
                     DAG.getConstant(0x1fbc, DL, MVT::i32),
                     MachinePointerInfo(), Align(4),
                     MachineMemOperand::MOInvariant |
                         MachineMemOperand::MODereferenceable);
}

// A thread-local variable's address.  Local and initial exec add a pool
// word, tlsle(sym) or tlsie(sym), to the thread pointer; the dynamic models
// pass the address of a pool pair {tlsmod(sym), tlsoff(sym)} to
// __tls_get_addr.
SDValue C33TargetLowering::lowerGlobalTLSAddress(SDValue Op,
                                                 SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto *N = cast<GlobalAddressSDNode>(Op);
  if (!Subtarget.isFDPIC() && !Subtarget.isLinuxELF())
    report_fatal_error("C33: thread-local storage needs the Linux target");
  const GlobalValue *GV = N->getGlobal();
  SDValue DP = getFDPICValue(DAG, DL);
  SDValue Sym = DAG.getTargetGlobalAddress(GV, DL, MVT::i32);
  TLSModel::Model Model = getTargetMachine().getTLSModel(GV);
  SDValue Addr;
  if (Model == TLSModel::LocalExec || Model == TLSModel::InitialExec) {
    unsigned Kind = Model == TLSModel::LocalExec ? C33::POOL_TLSLE
                                                 : C33::POOL_TLSIE;
    SDValue Off = DAG.getNode(C33ISD::POOL, DL, MVT::i32, DP, Sym,
                              DAG.getTargetConstant(Kind, DL, MVT::i32));
    Addr = DAG.getNode(ISD::ADD, DL, MVT::i32, getThreadPointer(DAG, DL), Off);
  } else {
    SDValue Pair = DAG.getNode(C33ISD::POOLADDR, DL, MVT::i32, DP, Sym,
                               DAG.getTargetConstant(C33::POOL_TLSGD, DL,
                                                     MVT::i32));
    ArgListTy Args;
    Args.emplace_back(Pair, PointerType::getUnqual(*DAG.getContext()));
    TargetLowering::CallLoweringInfo CLI(DAG);
    CLI.setDebugLoc(DL)
        .setChain(DAG.getEntryNode())
        .setLibCallee(CallingConv::C, PointerType::getUnqual(*DAG.getContext()),
                      DAG.getExternalSymbol("__tls_get_addr", MVT::i32),
                      std::move(Args));
    Addr = LowerCallTo(CLI).first;
  }
  if (N->getOffset())
    Addr = DAG.getNode(ISD::ADD, DL, MVT::i32, Addr,
                       DAG.getConstant(N->getOffset(), DL, MVT::i32));
  return Addr;
}

//===----------------------------------------------------------------------===//
// Floating point on the extended core
//===----------------------------------------------------------------------===//

unsigned C33TargetLowering::getNumRegisters(LLVMContext &Ctx, EVT VT,
                                            std::optional<MVT> RegVT) const {
  if (RegVT == MVT::Untyped && (VT == MVT::i64 || VT == MVT::f64))
    return 1;
  return TargetLowering::getNumRegisters(Ctx, VT, RegVT);
}

MVT C33TargetLowering::getRegisterTypeForCallingConv(LLVMContext &Ctx,
                                                     CallingConv::ID CC,
                                                     EVT VT) const {
  // C vector arguments are coerced by Clang. Keep the lane-wise integer
  // convention for vector values introduced by IR transformations.
  if (Subtarget.hasMMU() && VT.isVector()) {
    EVT Elt = VT.getVectorElementType();
    return Elt.isFloatingPoint()
               ? MVT::i32
               : TargetLowering::getRegisterTypeForCallingConv(Ctx, CC, Elt);
  }
  return TargetLowering::getRegisterTypeForCallingConv(Ctx, CC, VT);
}

unsigned
C33TargetLowering::getNumRegistersForCallingConv(LLVMContext &Ctx,
                                                 CallingConv::ID CC,
                                                 EVT VT) const {
  if (Subtarget.hasMMU() && VT.isVector()) {
    EVT Elt = VT.getVectorElementType();
    unsigned Parts = Elt == MVT::f64
                         ? 2
                         : TargetLowering::getNumRegistersForCallingConv(
                               Ctx, CC, Elt);
    return VT.getVectorNumElements() * Parts;
  }
  return TargetLowering::getNumRegistersForCallingConv(Ctx, CC, VT);
}

unsigned C33TargetLowering::getVectorTypeBreakdownForCallingConv(
    LLVMContext &Ctx, CallingConv::ID CC, EVT VT, EVT &IntermediateVT,
    unsigned &NumIntermediates, MVT &RegisterVT) const {
  if (!Subtarget.hasMMU())
    return TargetLowering::getVectorTypeBreakdownForCallingConv(
        Ctx, CC, VT, IntermediateVT, NumIntermediates, RegisterVT);
  IntermediateVT = VT.getVectorElementType();
  NumIntermediates = VT.getVectorNumElements();
  RegisterVT = getRegisterTypeForCallingConv(Ctx, CC, VT);
  return getNumRegistersForCallingConv(Ctx, CC, VT);
}

// Keep the integer pair opaque to type legalization: one LL/SC or
// inline-asm operand, with two ordinary i32 values on either side.
static SDValue buildGPRPair(SelectionDAG &DAG, const SDLoc &DL, SDValue V) {
  auto [Lo, Hi] = DAG.SplitScalar(V, DL, MVT::i32, MVT::i32);
  return DAG.getNode(C33ISD::BUILD_GPR_PAIR, DL, MVT::Untyped, Lo, Hi);
}

static SDValue splitGPRPair(SelectionDAG &DAG, const SDLoc &DL, SDValue V) {
  SDValue Words = DAG.getNode(C33ISD::SPLIT_GPR_PAIR, DL,
                              DAG.getVTList(MVT::i32, MVT::i32), V);
  return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i64, Words, Words.getValue(1));
}

// An explicit integer-register constraint can request the bits of a
// double. Ordinary scalar FP calls keep the value in a single register.
bool C33TargetLowering::splitValueIntoRegisterParts(
    SelectionDAG &DAG, const SDLoc &DL, SDValue Val, SDValue *Parts,
    unsigned NumParts, MVT PartVT, std::optional<CallingConv::ID> CC) const {
  if (NumParts == 1 && PartVT == MVT::Untyped &&
      (Val.getValueType() == MVT::i64 || Val.getValueType() == MVT::f64)) {
    Parts[0] = buildGPRPair(DAG, DL, DAG.getBitcast(MVT::i64, Val));
    return true;
  }
  if (!Subtarget.hasMMU() || Val.getValueType() != MVT::f64 ||
      PartVT != MVT::i32 || NumParts != 2)
    return false;
  SDValue Split = DAG.getNode(C33ISD::SPLIT_F64, DL,
                              DAG.getVTList(MVT::i32, MVT::i32), Val);
  Parts[0] = Split.getValue(0);
  Parts[1] = Split.getValue(1);
  return true;
}

SDValue C33TargetLowering::joinRegisterPartsIntoValue(
    SelectionDAG &DAG, const SDLoc &DL, const SDValue *Parts,
    unsigned NumParts, MVT PartVT, EVT ValueVT,
    std::optional<CallingConv::ID> CC) const {
  if (NumParts == 1 && PartVT == MVT::Untyped &&
      (ValueVT == MVT::i64 || ValueVT == MVT::f64))
    return DAG.getBitcast(ValueVT, splitGPRPair(DAG, DL, Parts[0]));
  if (!Subtarget.hasMMU() || ValueVT != MVT::f64 || PartVT != MVT::i32 ||
      NumParts != 2)
    return SDValue();
  return DAG.getNode(C33ISD::BUILD_F64, DL, MVT::f64, Parts[0], Parts[1]);
}

// The extended core loads and stores a halfword or word at any address in
// RAM (kv260/MMU.md 8.2). Narrow SIMD loads and stores also allow it.
bool C33TargetLowering::allowsMisalignedMemoryAccesses(
    EVT VT, unsigned, Align, MachineMemOperand::Flags, unsigned *Fast) const {
  bool Vector = Subtarget.hasMMU() && VT.isVector() &&
                (VT.is128BitVector() || VT.is64BitVector());
  if (!Vector && (!Subtarget.hasMMU() || (VT != MVT::i16 && VT != MVT::i32 &&
                                          VT != MVT::f32 && VT != MVT::f64)))
    return false;
  if (Fast)
    *Fast = 1;
  return true;
}

// Every constant is loaded word by word.
bool C33TargetLowering::isFPImmLegal(const APFloat &, EVT VT, bool) const {
  return Subtarget.hasMMU() && (VT == MVT::f32 || VT == MVT::f64);
}

// clz.w and ctz.w of zero are 32.
bool C33TargetLowering::isCheapToSpeculateCttz(Type *Ty) const {
  return Subtarget.hasMMU() && Ty->getScalarSizeInBits() <= 32;
}
bool C33TargetLowering::isCheapToSpeculateCtlz(Type *Ty) const {
  return Subtarget.hasMMU() && Ty->getScalarSizeInBits() <= 32;
}

// i64 is two GPR values and f64 one D register.
SDValue C33TargetLowering::lowerBITCAST(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue Src = Op.getOperand(0);
  if (Op.getValueType() == MVT::f64 && Src.getValueType() == MVT::i64) {
    auto [Lo, Hi] = DAG.SplitScalar(Src, DL, MVT::i32, MVT::i32);
    return DAG.getNode(C33ISD::BUILD_F64, DL, MVT::f64, Lo, Hi);
  }
  if (Op.getValueType() == MVT::i64 && Src.getValueType() == MVT::f64) {
    SDValue Split = DAG.getNode(C33ISD::SPLIT_F64, DL,
                                DAG.getVTList(MVT::i32, MVT::i32), Src);
    return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i64, Split,
                       Split.getValue(1));
  }
  // Between i32 and f32 it is a register copy; other types expand.
  if (Op.getValueType() == MVT::f32 && Src.getValueType() == MVT::i32)
    return Op;
  return SDValue();
}

void C33TargetLowering::ReplaceNodeResults(SDNode *N,
                                           SmallVectorImpl<SDValue> &Results,
                                           SelectionDAG &DAG) const {
  if (Subtarget.hasMMU() && replaceVectorResults(N, Results, DAG))
    return;
  switch (N->getOpcode()) {
  case ISD::BITCAST:
    if (SDValue V = lowerBITCAST(SDValue(N, 0), DAG))
      Results.push_back(V);
    return;
  case ISD::ATOMIC_LOAD:
  case ISD::ATOMIC_SWAP:
  case ISD::ATOMIC_CMP_SWAP:
    replaceAtomic64(N, Results, DAG);
    return;
  default:
    return;
  }
}

// An eight-byte atomic load, exchange or compare-and-swap. The extended core's
// ll.d and sc.d transfer an integer pair. The PE core's
// sequences work on two words.
void C33TargetLowering::replaceAtomic64(SDNode *N,
                                        SmallVectorImpl<SDValue> &Results,
                                        SelectionDAG &DAG) const {
  SDLoc DL(N);
  auto *A = cast<AtomicSDNode>(N);
  bool MMU = Subtarget.hasMMU();
  bool Cas = N->getOpcode() == ISD::ATOMIC_CMP_SWAP;
  unsigned Opcode = Cas ? (MMU ? C33::LLSC_CMP_SWAP64 : C33::ATOMIC_CMP_SWAP64)
                    : N->getOpcode() == ISD::ATOMIC_SWAP
                        ? (MMU ? C33::LLSC_SWAP64 : C33::ATOMIC_SWAP64)
                        : (MMU ? C33::LLD : C33::ATOMIC_LOAD64);
  SmallVector<SDValue, 6> Ops = {A->getBasePtr()};
  auto AddWords = [&](SDValue V) {
    auto [Lo, Hi] = DAG.SplitScalar(V, DL, MVT::i32, MVT::i32);
    Ops.append({Lo, Hi});
  };
  if (Cas)
    AddWords(N->getOperand(2));
  if (N->getOpcode() != ISD::ATOMIC_LOAD) {
    SDValue New = N->getOperand(Cas ? 3 : 2);
    if (MMU)
      Ops.push_back(buildGPRPair(DAG, DL, New));
    else
      AddWords(New);
  }
  Ops.push_back(A->getChain());
  SDVTList VTs = MMU ? DAG.getVTList(MVT::Untyped, MVT::Other)
                     : DAG.getVTList(MVT::i32, MVT::i32, MVT::Other);
  MachineSDNode *MN = DAG.getMachineNode(Opcode, DL, VTs, Ops);
  DAG.setNodeMemRefs(MN, {A->getMemOperand()});
  if (MMU)
    Results.push_back(splitGPRPair(DAG, DL, SDValue(MN, 0)));
  else
    Results.push_back(DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i64,
                                  SDValue(MN, 0), SDValue(MN, 1)));
  Results.push_back(SDValue(MN, MMU ? 1 : 2));
}

SDValue C33TargetLowering::PerformDAGCombine(SDNode *N,
                                             DAGCombinerInfo &DCI) const {
  if (N->getOpcode() == C33ISD::SPLIT_F64 &&
      N->getOperand(0).getOpcode() == C33ISD::BUILD_F64)
    return DCI.CombineTo(N, N->getOperand(0).getOperand(0),
                         N->getOperand(0).getOperand(1));
  if (Subtarget.hasMMU())
    return combineVector(N, DCI);
  return SDValue();
}

// fneg, fabs and fcopysign change the sign bit, in the high word.
SDValue C33TargetLowering::lowerFPSignOp(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  auto Split = [&](SDValue V) -> std::pair<SDValue, SDValue> {
    if (V.getValueType() == MVT::f32)
      return {SDValue(), DAG.getNode(ISD::BITCAST, DL, MVT::i32, V)};
    SDValue S = DAG.getNode(C33ISD::SPLIT_F64, DL,
                            DAG.getVTList(MVT::i32, MVT::i32), V);
    return {S, S.getValue(1)};
  };
  auto [Lo, Hi] = Split(Op.getOperand(0));
  SDValue Sign = DAG.getConstant(0x80000000, DL, MVT::i32);
  if (Op.getOpcode() == ISD::FNEG) {
    Hi = DAG.getNode(ISD::XOR, DL, MVT::i32, Hi, Sign);
  } else {
    Hi = DAG.getNode(ISD::AND, DL, MVT::i32, Hi,
                     DAG.getConstant(0x7fffffff, DL, MVT::i32));
    if (Op.getOpcode() == ISD::FCOPYSIGN)
      Hi = DAG.getNode(ISD::OR, DL, MVT::i32, Hi,
                       DAG.getNode(ISD::AND, DL, MVT::i32,
                                   Split(Op.getOperand(1)).second, Sign));
  }
  if (!Lo)
    return DAG.getNode(ISD::BITCAST, DL, MVT::f32, Hi);
  return DAG.getNode(C33ISD::BUILD_F64, DL, MVT::f64, Lo, Hi);
}

// The branch that reads each condition from the flags of fcmp, where an unordered
// pair sets N and V apart and C (kv260/MMU.md, section 8.8).
static C33::CondCode getC33FPCC(ISD::CondCode CC) {
  switch (CC) {
  case ISD::SETEQ:
  case ISD::SETOEQ: return C33::COND_EQ;
  case ISD::SETNE:
  case ISD::SETUNE: return C33::COND_NE;
  case ISD::SETLT:
  case ISD::SETOLT: return C33::COND_LT;
  case ISD::SETLE:
  case ISD::SETOLE: return C33::COND_LE;
  case ISD::SETGT:
  case ISD::SETOGT: return C33::COND_UGT;
  case ISD::SETGE:
  case ISD::SETOGE: return C33::COND_UGE;
  case ISD::SETUGT: return C33::COND_GT;
  case ISD::SETUGE: return C33::COND_GE;
  case ISD::SETULT: return C33::COND_ULT;
  case ISD::SETULE: return C33::COND_ULE;
  default:
    llvm_unreachable("unsupported floating-point condition");
  }
}

static C33::CondCode getC33CC(ISD::CondCode CC) {
  switch (CC) {
  case ISD::SETEQ:  return C33::COND_EQ;
  case ISD::SETNE:  return C33::COND_NE;
  case ISD::SETGT:  return C33::COND_GT;
  case ISD::SETGE:  return C33::COND_GE;
  case ISD::SETLT:  return C33::COND_LT;
  case ISD::SETLE:  return C33::COND_LE;
  case ISD::SETUGT: return C33::COND_UGT;
  case ISD::SETUGE: return C33::COND_UGE;
  case ISD::SETULT: return C33::COND_ULT;
  case ISD::SETULE: return C33::COND_ULE;
  default:
    llvm_unreachable("unsupported integer condition");
  }
}

// cmp %rd,%rs or cmp %rd,imm: the left operand must be a register.
SDValue C33TargetLowering::emitCmp(SDValue LHS, SDValue RHS, ISD::CondCode CC,
                                   SDValue &C33CC, const SDLoc &DL,
                                   SelectionDAG &DAG) const {
  if (LHS.getValueType().isFloatingPoint()) {
    C33CC = DAG.getTargetConstant(getC33FPCC(CC), DL, MVT::i32);
    return DAG.getNode(C33ISD::FCMP, DL, MVT::Glue, LHS, RHS);
  }
  if (isa<ConstantSDNode>(LHS) && !isa<ConstantSDNode>(RHS)) {
    std::swap(LHS, RHS);
    CC = ISD::getSetCCSwappedOperands(CC);
  }
  C33CC = DAG.getTargetConstant(getC33CC(CC), DL, MVT::i32);
  return DAG.getNode(C33ISD::CMP, DL, MVT::Glue, LHS, RHS);
}

SDValue C33TargetLowering::lowerBR_CC(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  SDValue Chain = Op.getOperand(0);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(1))->get();
  SDValue C33CC;
  SDValue Glue = emitCmp(Op.getOperand(2), Op.getOperand(3), CC, C33CC, DL, DAG);
  return DAG.getNode(C33ISD::BR_CC, DL, MVT::Other, Chain, Op.getOperand(4),
                     C33CC, Glue);
}

SDValue C33TargetLowering::lowerSELECT_CC(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(4))->get();
  SDValue C33CC;
  SDValue Glue = emitCmp(Op.getOperand(0), Op.getOperand(1), CC, C33CC, DL, DAG);
  return DAG.getNode(C33ISD::SELECT_CC, DL, Op.getValueType(),
                     Op.getOperand(2), Op.getOperand(3), C33CC, Glue);
}

// The return address is the word call pushed, just below the incoming stack
// arguments.  Outer frames are not chained, so a deeper level is 0.
SDValue C33TargetLowering::lowerRETURNADDR(SDValue Op,
                                           SelectionDAG &DAG) const {
  SDLoc DL(Op);
  if (Op.getConstantOperandVal(0) != 0)
    return DAG.getConstant(0, DL, MVT::i32);
  MachineFrameInfo &MFI = DAG.getMachineFunction().getFrameInfo();
  MFI.setReturnAddressIsTaken(true);
  int FI = MFI.CreateFixedObject(4, -4, /*IsImmutable=*/true);
  return DAG.getLoad(MVT::i32, DL, DAG.getEntryNode(),
                     DAG.getFrameIndex(FI, MVT::i32),
                     MachinePointerInfo::getFixedStack(DAG.getMachineFunction(),
                                                       FI));
}

// The frame address is the frame pointer, %r3, which taking it requires.
SDValue C33TargetLowering::lowerFRAMEADDR(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  if (Op.getConstantOperandVal(0) != 0)
    return DAG.getConstant(0, DL, MVT::i32);
  DAG.getMachineFunction().getFrameInfo().setFrameAddressIsTaken(true);
  return DAG.getCopyFromReg(DAG.getEntryNode(), DL, C33::R3, MVT::i32);
}

SDValue C33TargetLowering::lowerVASTART(SDValue Op, SelectionDAG &DAG) const {
  MachineFunction &MF = DAG.getMachineFunction();
  C33MachineFunctionInfo *FuncInfo = MF.getInfo<C33MachineFunctionInfo>();
  SDLoc DL(Op);
  SDValue FI = DAG.getFrameIndex(FuncInfo->getVarArgsFrameIndex(), MVT::i32);
  const Value *SV = cast<SrcValueSDNode>(Op.getOperand(2))->getValue();
  return DAG.getStore(Op.getOperand(0), DL, FI, Op.getOperand(1),
                      MachinePointerInfo(SV));
}

// select: a branch around a move.
MachineBasicBlock *
C33TargetLowering::EmitInstrWithCustomInserter(MachineInstr &MI,
                                               MachineBasicBlock *BB) const {
  assert((MI.getOpcode() == C33::SELECT || MI.getOpcode() == C33::SELECT_S ||
          MI.getOpcode() == C33::SELECT_D) &&
         "unexpected custom inserter");
  const TargetInstrInfo &TII = *Subtarget.getInstrInfo();
  DebugLoc DL = MI.getDebugLoc();
  const BasicBlock *LLVMBB = BB->getBasicBlock();
  MachineFunction::iterator It = ++BB->getIterator();

  //   ThisMBB:  jrcc SinkMBB
  //   FalseMBB:
  //   SinkMBB:  %rd = phi [%t, ThisMBB], [%f, FalseMBB]
  MachineBasicBlock *ThisMBB = BB;
  MachineFunction *MF = BB->getParent();
  MachineBasicBlock *FalseMBB = MF->CreateMachineBasicBlock(LLVMBB);
  MachineBasicBlock *SinkMBB = MF->CreateMachineBasicBlock(LLVMBB);
  MF->insert(It, FalseMBB);
  MF->insert(It, SinkMBB);

  SinkMBB->splice(SinkMBB->begin(), BB,
                  std::next(MachineBasicBlock::iterator(MI)), BB->end());
  SinkMBB->transferSuccessorsAndUpdatePHIs(BB);

  BB->addSuccessor(FalseMBB);
  BB->addSuccessor(SinkMBB);
  BuildMI(BB, DL, TII.get(C33::Bcc))
      .addMBB(SinkMBB)
      .addImm(MI.getOperand(3).getImm());

  FalseMBB->addSuccessor(SinkMBB);

  BuildMI(*SinkMBB, SinkMBB->begin(), DL, TII.get(C33::PHI),
          MI.getOperand(0).getReg())
      .addReg(MI.getOperand(1).getReg())
      .addMBB(ThisMBB)
      .addReg(MI.getOperand(2).getReg())
      .addMBB(FalseMBB);

  MI.eraseFromParent();
  return SinkMBB;
}

//===----------------------------------------------------------------------===//
// Addressing, immediates, inline assembly
//===----------------------------------------------------------------------===//

// [%rb] with a 0-26-bit displacement.
bool C33TargetLowering::isLegalAddressingMode(const DataLayout &DL,
                                              const AddrMode &AM, Type *Ty,
                                              unsigned AS,
                                              Instruction *I) const {
  if (AM.BaseGV)
    return false;
  if (AM.Scale)
    return false;
  if (Ty && Ty->isVectorTy() && Subtarget.hasMMU())
    return isInt<12>(AM.BaseOffs);
  return AM.BaseOffs >= 0 && isUInt<26>(AM.BaseOffs);
}

// The core runs a loop from its fetch queue, two 16-byte lines, only while
// the body ends within about 27 bytes of the start of its first line; past
// that, each iteration fetches it again from memory.  A body of 12 bytes or
// less fits at any offset and one past 26 at none, so only an innermost loop
// between the two is aligned, to the start of a line.
Align C33TargetLowering::getPrefLoopAlignment(MachineLoop *ML) const {
  if (!ML || !ML->isInnermost())
    return Align(2);
  const TargetInstrInfo *TII = Subtarget.getInstrInfo();
  unsigned Size = 0;
  for (MachineBasicBlock *MBB : ML->blocks())
    for (const MachineInstr &MI : *MBB)
      Size += TII->getInstSizeInBytes(MI);
  return Size > 12 && Size <= 26 ? Align(16) : Align(2);
}

// A global register variable: the kernel's current_stack_pointer is %sp.
Register C33TargetLowering::getRegisterByName(const char *RegName, LLT VT,
                                              const MachineFunction &MF) const {
  Register Reg = StringSwitch<Register>(RegName)
                     .Case("sp", C33::SP)
                     .Case("r15", C33::R15)
                     .Default(Register());
  if (!Reg)
    report_fatal_error(Twine("C33: invalid register name for a global "
                             "register variable: ") +
                       RegName);
  return Reg;
}

// A load or store of N bytes whose base moves on by N afterwards: the
// [%rb]+ form.  The base cannot be %sp.
bool C33TargetLowering::getPostIndexedAddressParts(
    SDNode *N, SDNode *Op, SDValue &Base, SDValue &Offset,
    ISD::MemIndexedMode &AM, SelectionDAG &DAG) const {
  EVT VT;
  SDValue Ptr;
  if (auto *LD = dyn_cast<LoadSDNode>(N)) {
    VT = LD->getMemoryVT();
    Ptr = LD->getBasePtr();
  } else if (auto *ST = dyn_cast<StoreSDNode>(N)) {
    VT = ST->getMemoryVT();
    Ptr = ST->getBasePtr();
  } else {
    return false;
  }
  bool Vector = Subtarget.hasMMU() &&
                (VT.is128BitVector() || VT == MVT::f32 || VT == MVT::f64);
  if (!Vector && VT != MVT::i8 && VT != MVT::i16 && VT != MVT::i32)
    return false;
  if (Op->getOpcode() != ISD::ADD || Op->getOperand(0) != Ptr)
    return false;
  auto *C = dyn_cast<ConstantSDNode>(Op->getOperand(1));
  if (!C || (Vector ? !isInt<12>(C->getSExtValue())
                    : C->getZExtValue() != VT.getStoreSize()))
    return false;
  if (isa<FrameIndexSDNode>(Ptr))
    return false;
  Base = Ptr;
  Offset = Op->getOperand(1);
  AM = ISD::POST_INC;
  return true;
}

// Exchange of one or two words is an instruction sequence; everything else
// loops on compare-and-swap.
TargetLowering::AtomicExpansionKind
C33TargetLowering::shouldExpandAtomicRMWInIR(const AtomicRMWInst *RMW) const {
  if (RMW->getOperation() == AtomicRMWInst::Xchg &&
      (RMW->getType()->isIntegerTy(32) || RMW->getType()->isIntegerTy(64)))
    return AtomicExpansionKind::None;
  return AtomicExpansionKind::CmpXChg;
}

// An eight-byte store is an exchange.
TargetLowering::AtomicExpansionKind
C33TargetLowering::shouldExpandAtomicStoreInIR(StoreInst *SI) const {
  return SI->getValueOperand()->getType()->getPrimitiveSizeInBits() == 64
             ? AtomicExpansionKind::Expand
             : AtomicExpansionKind::None;
}

// The extended core orders accesses with fence: before a release and after an
// acquire.
bool C33TargetLowering::shouldInsertFencesForAtomic(
    const Instruction *I) const {
  return Subtarget.hasMMU();
}

bool C33TargetLowering::isLegalICmpImmediate(int64_t Imm) const {
  return isInt<6>(Imm);
}

bool C33TargetLowering::isLegalAddImmediate(int64_t Imm) const {
  return isUInt<6>(Imm) || isUInt<6>(-Imm);
}

TargetLowering::ConstraintType
C33TargetLowering::getConstraintType(StringRef Constraint) const {
  if (Constraint == "r" || (Subtarget.hasMMU() && Constraint == "f"))
    return C_RegisterClass;
  return TargetLowering::getConstraintType(Constraint);
}

std::pair<unsigned, const TargetRegisterClass *>
C33TargetLowering::getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                                                StringRef Constraint,
                                                MVT VT) const {
  if (Subtarget.hasMMU() && Constraint == "f") {
    if (VT == MVT::f32)
      return {0U, &C33::FPRRegClass};
    if (VT == MVT::f64)
      return {0U, &C33::DPRRegClass};
    return {0U, nullptr};
  }
  if (Constraint == "r") {
    if (Subtarget.hasMMU() && (VT == MVT::f64 || VT == MVT::i64))
      return {0U, &C33::GPRPairRegClass};
    return {0U, &C33::GPRRegClass};
  }
  return TargetLowering::getRegForInlineAsmConstraint(TRI, Constraint, VT);
}
