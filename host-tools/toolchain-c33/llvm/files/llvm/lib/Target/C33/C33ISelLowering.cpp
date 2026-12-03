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
  setOperationAction(ISD::SMUL_LOHI, MVT::i32, Expand);
  // add/adc and sub/sbc carry chains for 64-bit arithmetic.
  for (unsigned Op : {ISD::ADDC, ISD::ADDE, ISD::SUBC, ISD::SUBE})
    setOperationAction(Op, MVT::i32, Legal);
  setOperationAction(ISD::UMUL_LOHI, MVT::i32, Expand);

  for (unsigned Op : {ISD::CTLZ, ISD::CTTZ, ISD::CTPOP, ISD::SHL_PARTS,
                      ISD::SRA_PARTS, ISD::SRL_PARTS})
    setOperationAction(Op, MVT::i32, Expand);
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

  // Atomics of a word or less are inline: compare-and-swap and exchange mask
  // interrupts (ATOMIC_CMP_SWAP32, ATOMIC_SWAP32), narrower ones are masked
  // into a word, other read-modify-writes become compare-and-swap loops, and
  // loads, stores and fences on the single core are plain.  Wider ones call
  // libatomic.
  setMaxAtomicSizeInBitsSupported(32);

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
}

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
  bool OnStack = IsVarArg || Slot >= NumArgSlots;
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
    SDValue Val;
    if (VA.isRegLoc()) {
      Register VReg = RegInfo.createVirtualRegister(&C33::GPRRegClass);
      RegInfo.addLiveIn(VA.getLocReg(), VReg);
      Val = DAG.getCopyFromReg(Chain, DL, VReg, MVT::i32);
    } else if (Ins[I].Flags.isByVal()) {
      // The copy is the argument: its address.
      int FI = MFI.CreateFixedObject(Ins[I].Flags.getByValSize(),
                                     VA.getLocMemOffset(), true);
      InVals.push_back(DAG.getFrameIndex(FI, MVT::i32));
      continue;
    } else {
      int FI = MFI.CreateFixedObject(4, VA.getLocMemOffset(), true);
      Val = DAG.getLoad(MVT::i32, DL, Chain, DAG.getFrameIndex(FI, MVT::i32),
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
  Ops.push_back(DAG.getRegisterMask(TRI->getCallPreservedMask(MF, CLI.CallConv)));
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

SDValue C33TargetLowering::getFDPICValue(SelectionDAG &DAG,
                                         const SDLoc &DL) const {
  Register DP = DAG.getMachineFunction()
                    .getInfo<C33MachineFunctionInfo>()
                    ->getFDPICReg();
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
  switch (Op.getOpcode()) {
  case ISD::GlobalAddress:
  case ISD::ExternalSymbol:
  case ISD::BlockAddress:
  case ISD::JumpTable:
  case ISD::ConstantPool:
    return lowerAddress(Op, DAG);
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
        !GV->isThreadLocal() && !GV->hasSection())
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

// The thread pointer, which the kernel stores in a word of A0 RAM at
// C33_TLS_SLOT_ADDRESS (the kernel's <asm/tls.h>).  A thread's own value
// does not change while it runs.
SDValue C33TargetLowering::getThreadPointer(SelectionDAG &DAG,
                                            const SDLoc &DL) const {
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
  if (!Subtarget.isFDPIC())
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
  assert(MI.getOpcode() == C33::SELECT && "unexpected custom inserter");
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
  if (VT != MVT::i8 && VT != MVT::i16 && VT != MVT::i32)
    return false;
  if (Op->getOpcode() != ISD::ADD || Op->getOperand(0) != Ptr)
    return false;
  auto *C = dyn_cast<ConstantSDNode>(Op->getOperand(1));
  if (!C || C->getSExtValue() != VT.getStoreSize())
    return false;
  if (isa<FrameIndexSDNode>(Ptr))
    return false;
  Base = Ptr;
  Offset = Op->getOperand(1);
  AM = ISD::POST_INC;
  return true;
}

// Exchange of a word is an instruction sequence; everything else loops on
// compare-and-swap.
TargetLowering::AtomicExpansionKind
C33TargetLowering::shouldExpandAtomicRMWInIR(const AtomicRMWInst *RMW) const {
  if (RMW->getOperation() == AtomicRMWInst::Xchg &&
      RMW->getType()->isIntegerTy(32))
    return AtomicExpansionKind::None;
  return AtomicExpansionKind::CmpXChg;
}

bool C33TargetLowering::isLegalICmpImmediate(int64_t Imm) const {
  return isInt<6>(Imm);
}

bool C33TargetLowering::isLegalAddImmediate(int64_t Imm) const {
  return isUInt<6>(Imm) || isUInt<6>(-Imm);
}

TargetLowering::ConstraintType
C33TargetLowering::getConstraintType(StringRef Constraint) const {
  if (Constraint.size() == 1 && Constraint[0] == 'r')
    return C_RegisterClass;
  return TargetLowering::getConstraintType(Constraint);
}

std::pair<unsigned, const TargetRegisterClass *>
C33TargetLowering::getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                                                StringRef Constraint,
                                                MVT VT) const {
  if (Constraint.size() == 1 && Constraint[0] == 'r')
    return {0U, &C33::GPRRegClass};
  return TargetLowering::getRegForInlineAsmConstraint(TRI, Constraint, VT);
}
