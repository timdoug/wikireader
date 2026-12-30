//===-- C33ISelLoweringVector.cpp - C33 vector lowering -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The 128-bit vectors of the extended core (kv260/MMU.md 8.12): v16i8, v8i16,
// v4i32 and v4f32. Shorter vectors are widened, longer ones are split.
//
//===----------------------------------------------------------------------===//

#include "C33ISelLowering.h"
#include "C33SelectionDAGInfo.h"
#include "C33Subtarget.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/Support/KnownBits.h"

using namespace llvm;

static const MVT VectorTypes[] = {MVT::v16i8, MVT::v8i16, MVT::v4i32,
                                  MVT::v4f32};
static const MVT HalfTypes[] = {MVT::v8i8, MVT::v4i16, MVT::v2i32, MVT::v2f32};

void C33TargetLowering::setVectorActions() {
  setBooleanVectorContents(ZeroOrNegativeOneBooleanContent);

  for (MVT VT : VectorTypes) {
    for (unsigned Op = 0; Op != ISD::BUILTIN_OP_END; ++Op)
      setOperationAction(Op, VT, Expand);
    for (unsigned Op : {ISD::LOAD, ISD::STORE, ISD::BITCAST, ISD::UNDEF,
                        ISD::POISON, ISD::FREEZE, ISD::VSELECT})
      setOperationAction(Op, VT, Legal);
    for (unsigned Op :
         {ISD::BUILD_VECTOR, ISD::VECTOR_SHUFFLE, ISD::SCALAR_TO_VECTOR,
          ISD::EXTRACT_VECTOR_ELT, ISD::INSERT_VECTOR_ELT, ISD::SETCC})
      setOperationAction(Op, VT, Custom);
    for (MVT Inner : MVT::fixedlen_vector_valuetypes()) {
      setLoadExtAction({ISD::SEXTLOAD, ISD::ZEXTLOAD, ISD::EXTLOAD}, VT, Inner,
                       Expand);
      setTruncStoreAction(VT, Inner, Expand);
    }
    setIndexedLoadAction(ISD::POST_INC, VT, Legal);
    setIndexedStoreAction(ISD::POST_INC, VT, Legal);
    if (VT == MVT::v4f32)
      continue;
    for (unsigned Op : {ISD::ADD, ISD::SUB, ISD::AND, ISD::OR, ISD::XOR})
      setOperationAction(Op, VT, Legal);
    for (unsigned Op : {ISD::SHL, ISD::SRL, ISD::SRA})
      setOperationAction(Op, VT, Custom);
  }
  for (MVT VT : MVT::fixedlen_vector_valuetypes())
    setOperationAction(ISD::SIGN_EXTEND_INREG, VT, Expand);

  setOperationAction(ISD::SCALAR_TO_VECTOR, MVT::v4i32, Legal);
  setOperationAction(ISD::MUL, MVT::v8i16, Legal);
  setOperationAction(ISD::MUL, MVT::v16i8, Custom);
  for (unsigned Op : {ISD::UMIN, ISD::UMAX, ISD::UADDSAT, ISD::USUBSAT})
    setOperationAction(Op, MVT::v16i8, Legal);
  for (MVT VT : {MVT::v8i16, MVT::v4i32})
    for (unsigned Op : {ISD::SMIN, ISD::SMAX})
      setOperationAction(Op, VT, Legal);
  for (unsigned Op : {ISD::FADD, ISD::FSUB, ISD::FMUL})
    setOperationAction(Op, MVT::v4f32, Legal);
  for (unsigned Op : {ISD::FMINNUM, ISD::FMAXNUM, ISD::FMINIMUMNUM,
                      ISD::FMAXIMUMNUM})
    setOperationAction(Op, MVT::v4f32, Custom);
  setOperationAction(ISD::SINT_TO_FP, MVT::v4i32, Legal);
  setOperationAction(ISD::FP_TO_SINT, MVT::v4i32, Legal);

  // Eight bytes move with vld.d and vst.d.
  for (MVT VT : HalfTypes)
    for (unsigned Op : {ISD::LOAD, ISD::STORE, ISD::EXTRACT_SUBVECTOR,
                        ISD::CONCAT_VECTORS})
      setOperationAction(Op, VT, Custom);

  setTargetDAGCombine({ISD::ZERO_EXTEND, ISD::ANY_EXTEND, ISD::SIGN_EXTEND,
                       ISD::TRUNCATE, ISD::SINT_TO_FP, ISD::UINT_TO_FP,
                       ISD::FP_TO_SINT, ISD::FP_TO_UINT});
}

static MVT vectorOf(unsigned Bits) {
  return MVT::getVectorVT(MVT::getIntegerVT(Bits), 128 / Bits);
}

static bool isZeroVector(SDValue V) {
  V = peekThroughBitcasts(V);
  return ISD::isBuildVectorAllZeros(V.getNode());
}

//===----------------------------------------------------------------------===//
// Constants, splats and shuffles
//===----------------------------------------------------------------------===//

SDValue C33TargetLowering::lowerBUILD_VECTOR(SDValue Op,
                                             SelectionDAG &DAG) const {
  SDLoc DL(Op);
  MVT VT = Op.getSimpleValueType();
  auto *BV = cast<BuildVectorSDNode>(Op);
  unsigned Bits = VT.getScalarSizeInBits();

  bool Zeros = ISD::isBuildVectorAllZeros(BV);
  if (Zeros || ISD::isBuildVectorAllOnes(BV)) {
    if (VT == MVT::v4i32)
      return Op;
    return DAG.getBitcast(
        VT, Zeros ? DAG.getConstant(0, DL, MVT::v4i32)
                  : DAG.getAllOnesConstant(DL, MVT::v4i32));
  }

  auto Word = [&](SDValue V) {
    return V.getValueType() == MVT::f32 ? DAG.getBitcast(MVT::i32, V) : V;
  };
  auto Dup = [&](unsigned Lane, SDValue V) {
    return DAG.getBitcast(VT,
                          DAG.getNode(C33ISD::VDUP, DL, vectorOf(Lane), V));
  };

  APInt Splat, Undef;
  unsigned SplatBits;
  bool AnyUndef;
  if (BV->isConstantSplat(Splat, Undef, SplatBits, AnyUndef, 8) &&
      SplatBits <= 32)
    return Dup(SplatBits, DAG.getConstant(Splat.sext(32), DL, MVT::i32));
  if (SDValue V = BV->getSplatValue())
    return Dup(Bits, Word(V));
  // Other constants come from memory.
  if (BV->isConstant())
    return SDValue();

  // One word at a time.
  SDValue Words[4];
  unsigned PerWord = 32 / Bits;
  for (unsigned I = 0, E = VT.getVectorNumElements(); I != E; ++I) {
    SDValue V = Op.getOperand(I);
    if (V.isUndef())
      continue;
    V = Word(V);
    if (Bits < 32) {
      V = DAG.getNode(ISD::AND, DL, MVT::i32, V,
                      DAG.getConstant(maskTrailingOnes<uint32_t>(Bits), DL,
                                      MVT::i32));
      V = DAG.getNode(ISD::SHL, DL, MVT::i32, V,
                      DAG.getConstant(I % PerWord * Bits, DL, MVT::i32));
    }
    SDValue &W = Words[I / PerWord];
    W = W ? DAG.getNode(ISD::OR, DL, MVT::i32, W, V) : V;
  }
  SDValue First, R;
  for (unsigned I = 0; I != 4; ++I) {
    if (!Words[I] || Words[I] == First)
      continue;
    if (!R) {
      First = Words[I];
      R = DAG.getNode(C33ISD::VDUP, DL, MVT::v4i32, First);
    } else {
      R = DAG.getNode(ISD::INSERT_VECTOR_ELT, DL, MVT::v4i32, R, Words[I],
                      DAG.getVectorIdxConstant(I, DL));
    }
  }
  return DAG.getBitcast(VT, R);
}

SDValue C33TargetLowering::lowerVECTOR_SHUFFLE(SDValue Op,
                                               SelectionDAG &DAG) const {
  SDLoc DL(Op);
  MVT VT = Op.getSimpleValueType();
  SDValue A = DAG.getBitcast(MVT::v16i8, Op.getOperand(0));
  SDValue B = DAG.getBitcast(MVT::v16i8, Op.getOperand(1));
  bool AZero = isZeroVector(A), BZero = isZeroVector(B);

  // The mask in bytes: 0-15 from A, 16-31 from B, or -1.
  int Mask[16];
  unsigned Bytes = VT.getScalarSizeInBits() / 8;
  for (unsigned I = 0; I != 16; ++I) {
    int M = cast<ShuffleVectorSDNode>(Op)->getMaskElt(I / Bytes);
    Mask[I] = M < 0 ? -1 : M * Bytes + I % Bytes;
  }

  auto Node = [&](unsigned Opcode, MVT T, ArrayRef<SDValue> Ops) {
    SmallVector<SDValue, 3> Args;
    for (SDValue V : Ops)
      Args.push_back(V.getValueType().isVector() ? DAG.getBitcast(T, V) : V);
    return DAG.getBitcast(VT, DAG.getNode(Opcode, DL, T, Args));
  };
  auto Imm = [&](unsigned V) { return DAG.getConstant(V, DL, MVT::i32); };

  const std::pair<SDValue, SDValue> Orders[] = {{A, B}, {B, A}, {A, A}, {B, B}};
  for (auto [P, Q] : Orders) {
    if (P.isUndef())
      continue;
    // Does an instruction on P and Q that puts byte Want(I) in place I give
    // the shuffle? Any byte of a vector of zeros is as good as another.
    auto Matches = [&, P = P, Q = Q](auto Want) {
      for (unsigned I = 0; I != 16; ++I) {
        if (Mask[I] < 0)
          continue;
        unsigned W = Want(I);
        bool FromB = Mask[I] >= 16;
        if ((FromB ? B : A) != (W >= 16 ? Q : P))
          return false;
        if (!(FromB ? BZero : AZero) && (Mask[I] & 15) != int(W & 15))
          return false;
      }
      return true;
    };
    if (Matches([](unsigned I) { return I; }))
      return DAG.getBitcast(VT, P);
    for (unsigned L = 0; L != 4; ++L)
      if (Matches([L](unsigned I) { return L * 4 + I % 4; }))
        return Node(C33ISD::VDUPL, MVT::v4i32, {P, Imm(L)});
    for (unsigned S : {1, 2, 4, 8}) {
      MVT T = S == 8 ? MVT::v4i32 : vectorOf(S * 8);
      for (unsigned High : {0, 8})
        if (Matches([S, High](unsigned I) {
              return (I / S % 2) * 16 + High + I / S / 2 * S + I % S;
            }))
          return Node(S == 8 ? (High ? C33ISD::VZIPHD : C33ISD::VZIPLD)
                             : (High ? C33ISD::VZIPH : C33ISD::VZIPL),
                      T, {P, Q});
    }
    for (unsigned S : {1, 2})
      if (Matches([S](unsigned I) { return I / S * 2 * S + I % S; }))
        return Node(C33ISD::VUZP, vectorOf(S * 8), {P, Q});
    for (unsigned C = 1; C != 16; ++C)
      if (Matches([C](unsigned I) { return C + I; }))
        return Node(C33ISD::VALIGN, MVT::v16i8, {P, Q, Imm(C)});
  }

  // A table lookup. An index past the table gives zero.
  SmallVector<SDValue, 16> Index;
  for (int M : Mask) {
    if (M < 0) {
      Index.push_back(DAG.getUNDEF(MVT::i32));
      continue;
    }
    if (M >= 16 ? BZero : AZero)
      M = 255;
    Index.push_back(Imm(M));
  }
  SDValue First = AZero ? B : A, Second = BZero || B.isUndef() ? A : B;
  return Node(C33ISD::VTBL, MVT::v16i8,
              {First, Second, DAG.getBuildVector(MVT::v16i8, DL, Index)});
}

//===----------------------------------------------------------------------===//
// Elements
//===----------------------------------------------------------------------===//

// Extract or insert at a constant position, through the word that contains it.
// Other positions go through the stack.
SDValue C33TargetLowering::lowerVectorElement(SDValue Op,
                                              SelectionDAG &DAG) const {
  SDLoc DL(Op);
  bool Insert = Op.getOpcode() == ISD::INSERT_VECTOR_ELT;
  auto *C = dyn_cast<ConstantSDNode>(Op.getOperand(Insert ? 2 : 1));
  if (!C)
    return SDValue();
  SDValue V = Op.getOperand(0);
  MVT VT = V.getSimpleValueType();
  if (VT == MVT::v4i32)
    return Op;
  if (C->getZExtValue() >= VT.getVectorNumElements())
    return DAG.getUNDEF(Op.getValueType());

  unsigned Bits = VT.getScalarSizeInBits();
  unsigned Shift = C->getZExtValue() * Bits % 32;
  SDValue Lane = DAG.getVectorIdxConstant(C->getZExtValue() * Bits / 32, DL);
  SDValue Amount = DAG.getConstant(Shift, DL, MVT::i32);
  V = DAG.getBitcast(MVT::v4i32, V);
  auto Get = [&] {
    return DAG.getNode(ISD::EXTRACT_VECTOR_ELT, DL, MVT::i32, V, Lane);
  };
  if (!Insert) {
    SDValue W = Get();
    if (Bits == 32)
      return DAG.getBitcast(Op.getValueType(), W);
    return DAG.getNode(ISD::SRL, DL, MVT::i32, W, Amount);
  }
  SDValue New = Op.getOperand(1);
  if (Bits == 32) {
    New = DAG.getBitcast(MVT::i32, New);
  } else {
    uint32_t Field = maskTrailingOnes<uint32_t>(Bits);
    New = DAG.getNode(ISD::AND, DL, MVT::i32, New,
                      DAG.getConstant(Field, DL, MVT::i32));
    New = DAG.getNode(ISD::SHL, DL, MVT::i32, New, Amount);
    New = DAG.getNode(
        ISD::OR, DL, MVT::i32, New,
        DAG.getNode(ISD::AND, DL, MVT::i32, Get(),
                    DAG.getConstant(uint32_t(~(Field << Shift)), DL,
                                    MVT::i32)));
  }
  return DAG.getBitcast(VT, DAG.getNode(ISD::INSERT_VECTOR_ELT, DL, MVT::v4i32,
                                        V, New, Lane));
}

//===----------------------------------------------------------------------===//
// Comparisons and shifts
//===----------------------------------------------------------------------===//

// The core compares for equal and greater, and for greater or equal between
// binary32 values. Bytes compare unsigned, halfwords and words signed.
SDValue C33TargetLowering::lowerVectorSETCC(SDValue Op,
                                            SelectionDAG &DAG) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  SDValue L = Op.getOperand(0), R = Op.getOperand(1);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(2))->get();
  MVT In = L.getSimpleValueType();
  auto Cmp = [&](unsigned Opcode, SDValue A, SDValue B) {
    return DAG.getNode(Opcode, DL, VT, A, B);
  };
  auto Not = [&](SDValue V) { return DAG.getNOT(DL, V, VT); };

  if (In.isFloatingPoint()) {
    switch (CC) {
    case ISD::SETOEQ:
    case ISD::SETEQ:
      return Cmp(C33ISD::VCEQ, L, R);
    case ISD::SETUNE:
    case ISD::SETNE:
      return Not(Cmp(C33ISD::VCEQ, L, R));
    case ISD::SETOGT:
    case ISD::SETGT:
      return Cmp(C33ISD::VCGT, L, R);
    case ISD::SETOGE:
    case ISD::SETGE:
      return Cmp(C33ISD::VCGE, L, R);
    case ISD::SETOLT:
    case ISD::SETLT:
      return Cmp(C33ISD::VCGT, R, L);
    case ISD::SETOLE:
    case ISD::SETLE:
      return Cmp(C33ISD::VCGE, R, L);
    case ISD::SETUGT:
      return Not(Cmp(C33ISD::VCGE, R, L));
    case ISD::SETUGE:
      return Not(Cmp(C33ISD::VCGT, R, L));
    case ISD::SETULT:
      return Not(Cmp(C33ISD::VCGE, L, R));
    case ISD::SETULE:
      return Not(Cmp(C33ISD::VCGT, L, R));
    case ISD::SETONE:
    case ISD::SETUEQ: {
      SDValue V = DAG.getNode(ISD::OR, DL, VT, Cmp(C33ISD::VCGT, L, R),
                              Cmp(C33ISD::VCGT, R, L));
      return CC == ISD::SETONE ? V : Not(V);
    }
    case ISD::SETO:
    case ISD::SETUO: {
      SDValue V = DAG.getNode(ISD::AND, DL, VT, Cmp(C33ISD::VCEQ, L, L),
                              Cmp(C33ISD::VCEQ, R, R));
      return CC == ISD::SETO ? V : Not(V);
    }
    default:
      llvm_unreachable("unexpected condition");
    }
  }

  if (CC == ISD::SETEQ)
    return Cmp(C33ISD::VCEQ, L, R);
  if (CC == ISD::SETNE)
    return Not(Cmp(C33ISD::VCEQ, L, R));
  // The other signedness compares the same after a change of the top bits.
  if (ISD::isUnsignedIntSetCC(CC) != (In == MVT::v16i8)) {
    SDValue Top =
        DAG.getConstant(APInt::getSignMask(In.getScalarSizeInBits()), DL, In);
    L = DAG.getNode(ISD::XOR, DL, In, L, Top);
    R = DAG.getNode(ISD::XOR, DL, In, R, Top);
  }
  switch (CC) {
  case ISD::SETGT:
  case ISD::SETUGT:
    return Cmp(C33ISD::VCGT, L, R);
  case ISD::SETLT:
  case ISD::SETULT:
    return Cmp(C33ISD::VCGT, R, L);
  case ISD::SETGE:
  case ISD::SETUGE:
    return Not(Cmp(C33ISD::VCGT, R, L));
  case ISD::SETLE:
  case ISD::SETULE:
    return Not(Cmp(C33ISD::VCGT, L, R));
  default:
    llvm_unreachable("unexpected condition");
  }
}

// Shifts of every lane by one constant are instructions, on halfwords for
// bytes. Others go lane by lane.
SDValue C33TargetLowering::lowerVectorShift(SDValue Op,
                                            SelectionDAG &DAG) const {
  SDLoc DL(Op);
  MVT VT = Op.getSimpleValueType();
  unsigned Bits = VT.getScalarSizeInBits();
  APInt Count;
  if (!ISD::isConstantSplatVector(Op.getOperand(1).getNode(), Count))
    return DAG.UnrollVectorOp(Op.getNode());
  if (Count.uge(Bits))
    return DAG.getUNDEF(VT);
  unsigned N = Count.getZExtValue();
  unsigned Opcode = Op.getOpcode() == ISD::SHL   ? C33ISD::VSLL
                    : Op.getOpcode() == ISD::SRL ? C33ISD::VSRL
                                                 : C33ISD::VSRA;
  SDValue Amount = DAG.getConstant(N, DL, MVT::i32), V = Op.getOperand(0);
  if (VT != MVT::v16i8)
    return DAG.getNode(Opcode, DL, VT, V, Amount);

  auto Splat = [&](uint8_t B) { return DAG.getConstant(B, DL, VT); };
  bool Left = Opcode == C33ISD::VSLL;
  V = DAG.getNode(Left ? C33ISD::VSLL : C33ISD::VSRL, DL, MVT::v8i16,
                  DAG.getBitcast(MVT::v8i16, V), Amount);
  V = DAG.getNode(ISD::AND, DL, VT, DAG.getBitcast(VT, V),
                  Splat(Left ? 0xff << N : 0xff >> N));
  if (Opcode != C33ISD::VSRA)
    return V;
  SDValue Sign = Splat(0x80 >> N);
  return DAG.getNode(ISD::SUB, DL, VT, DAG.getNode(ISD::XOR, DL, VT, V, Sign),
                     Sign);
}

//===----------------------------------------------------------------------===//
// Dispatch
//===----------------------------------------------------------------------===//

SDValue C33TargetLowering::lowerVectorOperation(SDValue Op,
                                                SelectionDAG &DAG) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  switch (Op.getOpcode()) {
  case ISD::BUILD_VECTOR:
    return lowerBUILD_VECTOR(Op, DAG);
  case ISD::VECTOR_SHUFFLE:
    return lowerVECTOR_SHUFFLE(Op, DAG);
  case ISD::EXTRACT_VECTOR_ELT:
  case ISD::INSERT_VECTOR_ELT:
    return lowerVectorElement(Op, DAG);
  case ISD::SETCC:
    return lowerVectorSETCC(Op, DAG);
  case ISD::SHL:
  case ISD::SRL:
  case ISD::SRA:
    return lowerVectorShift(Op, DAG);
  case ISD::SCALAR_TO_VECTOR: {
    SDValue V = Op.getOperand(0);
    if (V.getValueType() == MVT::f32)
      V = DAG.getBitcast(MVT::i32, V);
    return DAG.getBitcast(
        VT, DAG.getNode(ISD::SCALAR_TO_VECTOR, DL, MVT::v4i32, V));
  }
  case ISD::MUL: {
    // Bytes: the low bytes of halfword products.
    auto Product = [&](unsigned Zip) {
      auto Wide = [&](SDValue V) {
        return DAG.getBitcast(MVT::v8i16, DAG.getNode(Zip, DL, VT, V, V));
      };
      return DAG.getBitcast(VT, DAG.getNode(ISD::MUL, DL, MVT::v8i16,
                                            Wide(Op.getOperand(0)),
                                            Wide(Op.getOperand(1))));
    };
    return DAG.getNode(C33ISD::VUZP, DL, VT, Product(C33ISD::VZIPL),
                       Product(C33ISD::VZIPH));
  }
  case ISD::FMINNUM:
  case ISD::FMAXNUM:
  case ISD::FMINIMUMNUM:
  case ISD::FMAXIMUMNUM: {
    // The instruction returns the second operand if either is a NaN.
    bool Min =
        Op.getOpcode() == ISD::FMINNUM || Op.getOpcode() == ISD::FMINIMUMNUM;
    SDValue A = Op.getOperand(0), B = Op.getOperand(1);
    SDValue V = DAG.getNode(Min ? C33ISD::VFMIN : C33ISD::VFMAX, DL, VT, A, B);
    if (Op->getFlags().hasNoNaNs() || DAG.isKnownNeverNaN(B))
      return V;
    return DAG.getNode(ISD::VSELECT, DL, VT,
                       DAG.getNode(C33ISD::VCEQ, DL, MVT::v4i32, B, B), V, A);
  }
  case ISD::STORE: {
    auto *ST = cast<StoreSDNode>(Op);
    EVT In = ST->getValue().getValueType();
    if (ST->isTruncatingStore() || !ST->isUnindexed() || !In.is64BitVector())
      return SDValue();
    EVT Wide = In.getDoubleNumVectorElementsVT(*DAG.getContext());
    SDValue V = DAG.getNode(ISD::CONCAT_VECTORS, DL, Wide, ST->getValue(),
                            DAG.getUNDEF(In));
    return DAG.getMemIntrinsicNode(
        C33ISD::VSTD, DL, DAG.getVTList(MVT::Other),
        {ST->getChain(), DAG.getBitcast(MVT::v4i32, V), ST->getBasePtr()}, In,
        ST->getMemOperand());
  }
  case ISD::CONCAT_VECTORS: {
    if (Op.getNumOperands() != 2 || Op.getOperand(1).isUndef() ||
        !VT.is128BitVector())
      return SDValue();
    // The low halves of two registers.
    SDValue Undef = DAG.getUNDEF(Op.getOperand(0).getValueType());
    auto Wide = [&](unsigned I) {
      return DAG.getNode(ISD::CONCAT_VECTORS, DL, VT, Op.getOperand(I), Undef);
    };
    unsigned N = VT.getVectorNumElements();
    SmallVector<int, 16> Mask;
    for (unsigned I = 0; I != N; ++I)
      Mask.push_back(I < N / 2 ? I : N / 2 + I);
    return DAG.getVectorShuffle(VT, DL, Wide(0), Wide(1), Mask);
  }
  default:
    return SDValue();
  }
}

// Results of eight bytes, which are widened to a register.
bool C33TargetLowering::replaceVectorResults(SDNode *N,
                                             SmallVectorImpl<SDValue> &Results,
                                             SelectionDAG &DAG) const {
  EVT VT = N->getValueType(0);
  if (!VT.isVector() || !VT.is64BitVector())
    return false;
  SDLoc DL(N);
  EVT Wide = VT.getDoubleNumVectorElementsVT(*DAG.getContext());
  switch (N->getOpcode()) {
  case ISD::LOAD: {
    auto *LD = cast<LoadSDNode>(N);
    if (LD->getExtensionType() != ISD::NON_EXTLOAD || !LD->isUnindexed())
      return true;
    SDValue V = DAG.getMemIntrinsicNode(
        C33ISD::VLDD, DL, DAG.getVTList(MVT::v4i32, MVT::Other),
        {LD->getChain(), LD->getBasePtr()}, VT, LD->getMemOperand());
    Results.push_back(DAG.getBitcast(Wide, V));
    Results.push_back(V.getValue(1));
    return true;
  }
  case ISD::EXTRACT_SUBVECTOR: {
    unsigned Index = N->getConstantOperandVal(1);
    unsigned Lanes = Wide.getVectorNumElements();
    if (Index % Lanes == 0)
      return true;
    SDValue Src = N->getOperand(0);
    if (Src.getValueType() != Wide)
      Src = DAG.getNode(ISD::EXTRACT_SUBVECTOR, DL, Wide, Src,
                        DAG.getVectorIdxConstant(alignDown(Index, Lanes), DL));
    SmallVector<int, 16> Mask(Lanes, -1);
    for (unsigned I = 0; I != Lanes / 2; ++I)
      Mask[I] = Index % Lanes + I;
    Results.push_back(
        DAG.getVectorShuffle(Wide, DL, Src, DAG.getUNDEF(Wide), Mask));
    return true;
  }
  default:
    return false;
  }
}

//===----------------------------------------------------------------------===//
// Conversions, before types are legal
//===----------------------------------------------------------------------===//

// The registers of a vector, and a vector made of registers.
static SmallVector<SDValue, 4> splitVector(SelectionDAG &DAG, const SDLoc &DL,
                                           SDValue V) {
  EVT VT = V.getValueType();
  MVT Reg = vectorOf(VT.getScalarSizeInBits());
  unsigned N = VT.getVectorNumElements(), Lanes = Reg.getVectorNumElements();
  if (N == Lanes)
    return {V};
  if (N < Lanes) {
    SmallVector<SDValue, 8> Parts(Lanes / N, DAG.getUNDEF(VT));
    Parts[0] = V;
    return {DAG.getNode(ISD::CONCAT_VECTORS, DL, Reg, Parts)};
  }
  SmallVector<SDValue, 4> Regs;
  for (unsigned I = 0; I != N; I += Lanes)
    Regs.push_back(DAG.getNode(ISD::EXTRACT_SUBVECTOR, DL, Reg, V,
                               DAG.getVectorIdxConstant(I, DL)));
  return Regs;
}

static SDValue joinVector(SelectionDAG &DAG, const SDLoc &DL, EVT VT,
                          ArrayRef<SDValue> Regs) {
  if (Regs.size() > 1)
    return DAG.getNode(ISD::CONCAT_VECTORS, DL, VT, Regs);
  if (Regs[0].getValueType() == VT)
    return Regs[0];
  return DAG.getNode(ISD::EXTRACT_SUBVECTOR, DL, VT, Regs[0],
                     DAG.getVectorIdxConstant(0, DL));
}

// Each step interleaves the lanes with zeros or with a copy. A signed value goes
// to the top of the lane and is shifted down at the end. Target nodes, because
// the generic combiner turns such a shuffle back into the extension.
static SDValue extendVector(SelectionDAG &DAG, const SDLoc &DL, SDValue Src,
                            EVT VT, unsigned Opcode) {
  unsigned From = Src.getScalarValueSizeInBits();
  unsigned To = VT.getScalarSizeInBits(), N = VT.getVectorNumElements();
  SmallVector<SDValue, 4> Regs = splitVector(DAG, DL, Src);
  for (unsigned Bits = From; Bits != To; Bits *= 2) {
    MVT T = vectorOf(Bits);
    unsigned Half = T.getVectorNumElements() / 2;
    SmallVector<SDValue, 4> Next;
    for (SDValue R : Regs)
      for (unsigned Zip : {C33ISD::VZIPL, C33ISD::VZIPH}) {
        if (Next.size() * Half >= N)
          break;
        SDValue Other =
            Opcode == ISD::ZERO_EXTEND ? DAG.getConstant(0, DL, T) : R;
        Next.push_back(DAG.getBitcast(vectorOf(2 * Bits),
                                      DAG.getNode(Zip, DL, T, R, Other)));
      }
    Regs = Next;
  }
  if (Opcode == ISD::SIGN_EXTEND)
    for (SDValue &R : Regs)
      R = DAG.getNode(ISD::SRA, DL, R.getValueType(), R,
                      DAG.getConstant(To - From, DL, R.getValueType()));
  return joinVector(DAG, DL, VT, Regs);
}

// Each step keeps the even lanes of a pair of registers.
static SDValue truncateVector(SelectionDAG &DAG, const SDLoc &DL, SDValue Src,
                              EVT VT) {
  SmallVector<SDValue, 4> Regs = splitVector(DAG, DL, Src);
  for (unsigned Bits = Src.getScalarValueSizeInBits();
       Bits != VT.getScalarSizeInBits(); Bits /= 2) {
    MVT T = vectorOf(Bits / 2);
    SmallVector<SDValue, 4> Next;
    for (unsigned I = 0; I < Regs.size(); I += 2)
      Next.push_back(
          DAG.getNode(C33ISD::VUZP, DL, T, DAG.getBitcast(T, Regs[I]),
                      DAG.getBitcast(T, Regs[std::min<unsigned>(
                                            I + 1, Regs.size() - 1)])));
    Regs = Next;
  }
  return joinVector(DAG, DL, VT, Regs);
}

namespace {
// Pixel arithmetic is written on 16-bit lanes and the result truncated to
// bytes. The low bytes of sums and of (x * y + x) >> 8 come from bytes alone,
// so the computation can stay in one register.
class ByteNarrowing {
  SelectionDAG &DAG;
  SDLoc DL;
  unsigned Truncations = 0;
  static constexpr MVT Bytes = MVT::v16i8;

  static bool isSplat(SDValue V, unsigned N) {
    APInt C;
    return ISD::isConstantSplatVector(V.getNode(), C) && C == N;
  }
  SDValue truncated(SDValue V) {
    ++Truncations;
    return truncateVector(DAG, DL, V, Bytes);
  }

  // y + 1, or a shuffle of a sum that adds 1 in the lanes it reads.
  bool matchPlusOne(SDValue V, SDValue &Y) {
    auto *S = dyn_cast<ShuffleVectorSDNode>(V);
    SDValue Sum = V;
    if (S) {
      if (!V.getOperand(1).isUndef())
        return false;
      Sum = V.getOperand(0);
    }
    if (Sum.getOpcode() != ISD::ADD ||
        Sum.getOperand(1).getOpcode() != ISD::BUILD_VECTOR)
      return false;
    for (unsigned I = 0, E = V.getValueType().getVectorNumElements(); I != E;
         ++I) {
      int Lane = S ? S->getMaskElt(I) : int(I);
      if (Lane < 0)
        continue;
      auto *C = dyn_cast<ConstantSDNode>(Sum.getOperand(1).getOperand(Lane));
      if (!C || !C->isOne())
        return false;
    }
    Y = Sum.getOperand(0);
    if (S)
      Y = DAG.getVectorShuffle(V.getValueType(), DL, Y,
                               DAG.getUNDEF(V.getValueType()), S->getMask());
    return true;
  }

  // The operands of (x * y + x) >> 8, also as (x * (y + 1)) >> 8.
  bool matchMultiply(SDValue V, SDValue &X, SDValue &Y) {
    if (V.getOpcode() != ISD::SRL || !isSplat(V.getOperand(1), 8))
      return false;
    V = V.getOperand(0);
    if (V.getOpcode() == ISD::ADD)
      for (unsigned I : {0, 1}) {
        SDValue M = V.getOperand(I), A = V.getOperand(1 - I);
        if (M.getOpcode() != ISD::MUL)
          continue;
        for (unsigned J : {0, 1})
          if (M.getOperand(J) == A) {
            X = A;
            Y = M.getOperand(1 - J);
            return fits(X) && fits(Y);
          }
      }
    if (V.getOpcode() == ISD::MUL)
      for (unsigned I : {0, 1}) {
        X = V.getOperand(1 - I);
        if (matchPlusOne(V.getOperand(I), Y))
          return fits(X) && fits(Y);
      }
    return false;
  }

  // Is every lane below 256?
  bool fits(SDValue V) {
    return DAG.computeKnownBits(V).countMinLeadingZeros() >= 8;
  }

public:
  ByteNarrowing(SelectionDAG &DAG, const SDLoc &DL) : DAG(DAG), DL(DL) {}

  unsigned truncations() const { return Truncations; }

  SDValue narrow(SDValue V, unsigned Depth = 0) {
    SDValue X, Y;
    if (Depth == 8)
      return truncated(V);
    switch (V.getOpcode()) {
    case ISD::ZERO_EXTEND:
    case ISD::SIGN_EXTEND:
    case ISD::ANY_EXTEND:
      if (V.getOperand(0).getValueType() == Bytes)
        return V.getOperand(0);
      break;
    case ISD::BUILD_VECTOR:
      if (ISD::isBuildVectorOfConstantSDNodes(V.getNode()))
        return DAG.getNode(ISD::TRUNCATE, DL, Bytes, V);
      break;
    case ISD::ADD:
    case ISD::SUB:
    case ISD::AND:
    case ISD::OR:
    case ISD::XOR:
      X = narrow(V.getOperand(0), Depth + 1);
      Y = narrow(V.getOperand(1), Depth + 1);
      return DAG.getNode(V.getOpcode(), DL, Bytes, X, Y);
    case ISD::VECTOR_SHUFFLE: {
      X = narrow(V.getOperand(0), Depth + 1);
      Y = V.getOperand(1).isUndef() ? DAG.getUNDEF(Bytes)
                                    : narrow(V.getOperand(1), Depth + 1);
      return DAG.getVectorShuffle(Bytes, DL, X, Y,
                                  cast<ShuffleVectorSDNode>(V)->getMask());
    }
    case ISD::SRL:
      if (matchMultiply(V, X, Y)) {
        X = narrow(X, Depth + 1);
        Y = narrow(Y, Depth + 1);
        return DAG.getNode(C33ISD::VMULA, DL, Bytes, X, Y);
      }
      break;
    default:
      break;
    }
    return truncated(V);
  }
};
} // namespace

SDValue C33TargetLowering::combineVector(SDNode *N,
                                         DAGCombinerInfo &DCI) const {
  EVT VT = N->getValueType(0);
  if (!DCI.isBeforeLegalize() || !VT.isFixedLengthVector() ||
      !isPowerOf2_32(VT.getVectorNumElements()) || VT.getVectorNumElements() < 2)
    return SDValue();
  SelectionDAG &DAG = DCI.DAG;
  SDLoc DL(N);
  SDValue Src = N->getOperand(0);
  EVT From = Src.getValueType().getVectorElementType();
  EVT To = VT.getVectorElementType();
  auto Lane = [](EVT T) {
    return T == MVT::i8 || T == MVT::i16 || T == MVT::i32;
  };
  EVT Words = VT.changeVectorElementType(*DAG.getContext(), MVT::i32);

  switch (N->getOpcode()) {
  case ISD::ZERO_EXTEND:
  case ISD::ANY_EXTEND:
  case ISD::SIGN_EXTEND:
    if (Lane(From) && Lane(To))
      return extendVector(DAG, DL, Src, VT, N->getOpcode());
    return SDValue();
  case ISD::TRUNCATE:
    if (VT == MVT::v16i8 && From == MVT::i16 &&
        Src.getOpcode() != ISD::BUILD_VECTOR) {
      ByteNarrowing Narrowing(DAG, DL);
      SDValue V = Narrowing.narrow(Src);
      if (Narrowing.truncations() <= 1)
        return V;
    }
    if (Lane(From) && Lane(To))
      return truncateVector(DAG, DL, Src, VT);
    return SDValue();
  case ISD::SINT_TO_FP:
  case ISD::UINT_TO_FP:
    if ((From == MVT::i8 || From == MVT::i16) && To == MVT::f32)
      return DAG.getNode(
          ISD::SINT_TO_FP, DL, VT,
          DAG.getNode(N->getOpcode() == ISD::SINT_TO_FP ? ISD::SIGN_EXTEND
                                                        : ISD::ZERO_EXTEND,
                      DL, Words, Src));
    return SDValue();
  case ISD::FP_TO_SINT:
  case ISD::FP_TO_UINT:
    if (From == MVT::f32 && (To == MVT::i8 || To == MVT::i16))
      return DAG.getNode(ISD::TRUNCATE, DL, VT,
                         DAG.getNode(ISD::FP_TO_SINT, DL, Words, Src));
    return SDValue();
  default:
    return SDValue();
  }
}
