//===-- C33InstrVector.td - C33 vector instructions --------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The vector instructions of the extended core (kv260/MMU.md 8.12): one ext
// word with the 13-bit field p, then a halfword with a group and two fields.
//
//===----------------------------------------------------------------------===//

// Inst holds the ext word in the low half, which comes first in memory.
class FVec<bits<4> group, dag outs, dag ins, string asmstr,
           list<dag> pattern = []>
    : Instruction {
  field bits<32> Inst;
  field bits<32> SoftFail = 0;
  bits<13> p;
  bits<4> a;
  bits<4> d;
  let Inst{12-0} = p;
  let Inst{15-13} = 0b110;
  let Inst{19-16} = d;
  let Inst{23-20} = a;
  let Inst{27-24} = group;
  let Inst{31-28} = 0b1111;

  let Namespace = "C33";
  let DecoderNamespace = "C33V";
  let Predicates = [HasMMU];
  let Size = 4;
  dag OutOperandList = outs;
  dag InOperandList = ins;
  let AsmString = asmstr;
  let Pattern = pattern;
  let hasSideEffects = 0;
}

// Group 0: %vd = %va op %vb.
class FVec3<bits<9> op, string asm>
    : FVec<0, (outs VR:$d), (ins VR:$a, VR:$b), asm # "\t$d, $a, $b"> {
  bits<4> b;
  let p{12-4} = op;
  let p{3-0} = b;
}
// Group 0 with one source.
class FVec2<bits<9> op, string asm>
    : FVec<0, (outs VR:$d), (ins VR:$a), asm # "\t$d, $a"> {
  let p{12-4} = op;
  let p{3-0} = 0;
}
// Group 1.
class FVec4<bits<5> op, string asm>
    : FVec<1, (outs VR:$d), (ins VR:$a, VR:$b, VR:$c),
           asm # "\t$d, $a, $b, $c"> {
  bits<4> b;
  bits<4> c;
  let p{12-8} = op;
  let p{7-4} = c;
  let p{3-0} = b;
}
// Group 2.
class FVecShift<bits<8> op, Operand count, string asm>
    : FVec<2, (outs VR:$d), (ins VR:$a, count:$n), asm # "\t$d, $a, $n"> {
  bits<5> n;
  let p{12-5} = op;
  let p{4-0} = n;
}
class FVecShiftH<bits<8> op, string asm>
    : FVec<2, (outs VR:$d), (ins VR:$a, uimm4:$n), asm # "\t$d, $a, $n"> {
  bits<4> n;
  let p{12-5} = op;
  let p{4} = 0;
  let p{3-0} = n;
}
// Group 3.
class FVecMove<bits<9> op, dag outs, dag ins, string asmstr>
    : FVec<3, outs, ins, asmstr> {
  let p{12-4} = op;
  let p{3-0} = 0;
}
class FVecLane<bits<9> op, dag outs, dag ins, string asmstr>
    : FVec<3, outs, ins, asmstr> {
  bits<2> lane;
  let p{12-4} = op;
  let p{3-2} = 0;
  let p{1-0} = lane;
}

//===----------------------------------------------------------------------===//
// Instructions
//===----------------------------------------------------------------------===//

let isCommutable = 1 in {
def VADDB  : FVec3<0, "vadd.b">;
def VADDH  : FVec3<1, "vadd.h">;
def VADDW  : FVec3<2, "vadd.w">;
def VCEQB  : FVec3<12, "vceq.b">;
def VCEQH  : FVec3<13, "vceq.h">;
def VCEQW  : FVec3<14, "vceq.w">;
def VMINB  : FVec3<16, "vmin.b">;
def VMINH  : FVec3<17, "vmin.h">;
def VMINW  : FVec3<18, "vmin.w">;
def VMAXB  : FVec3<20, "vmax.b">;
def VMAXH  : FVec3<21, "vmax.h">;
def VMAXW  : FVec3<22, "vmax.w">;
def VADDSB : FVec3<32, "vadds.b">;
def VMULNB : FVec3<34, "vmuln.b">;
def VMULH  : FVec3<35, "vmul.h">;
def VAND   : FVec3<36, "vand">;
def VOR    : FVec3<37, "vor">;
def VXOR   : FVec3<38, "vxor">;
def VFADDS : FVec3<64, "vfadd.s">;
def VFMULS : FVec3<66, "vfmul.s">;
def VFCEQS : FVec3<72, "vfceq.s">;
}
def VSUBB  : FVec3<4, "vsub.b">;
def VSUBH  : FVec3<5, "vsub.h">;
def VSUBW  : FVec3<6, "vsub.w">;
def VCGTB  : FVec3<8, "vcgt.b">;
def VCGTH  : FVec3<9, "vcgt.h">;
def VCGTW  : FVec3<10, "vcgt.w">;
def VZIPLB : FVec3<24, "vzipl.b">;
def VZIPLH : FVec3<25, "vzipl.h">;
def VZIPLW : FVec3<26, "vzipl.w">;
def VZIPLD : FVec3<27, "vzipl.d">;
def VZIPHB : FVec3<28, "vziph.b">;
def VZIPHH : FVec3<29, "vziph.h">;
def VZIPHW : FVec3<30, "vziph.w">;
def VZIPHD : FVec3<31, "vziph.d">;
def VSUBSB : FVec3<33, "vsubs.b">;
def VANDN  : FVec3<39, "vandn">;
def VUZPB  : FVec3<40, "vuzp.b">;
def VUZPH  : FVec3<41, "vuzp.h">;
def VPACKH : FVec3<42, "vpack.h">;
def VPACKB : FVec3<43, "vpack.b">;
def VMULAB : FVec3<44, "vmula.b">;
def VFSUBS : FVec3<65, "vfsub.s">;
def VFMINS : FVec3<68, "vfmin.s">;
def VFMAXS : FVec3<69, "vfmax.s">;
def VFCGTS : FVec3<73, "vfcgt.s">;
def VFCGES : FVec3<74, "vfcge.s">;
def VITOFS : FVec2<76, "vitof.s">;
def VFTOIS : FVec2<77, "vftoi.s">;

def VSEL   : FVec4<0, "vsel">;
def VTBL   : FVec4<1, "vtbl">;
def VALIGN : FVec<1, (outs VR:$d), (ins VR:$a, VR:$b, uimm4:$c),
                  "valign\t$d, $a, $b, $c"> {
  bits<4> b;
  bits<4> c;
  let p{12-8} = 2;
  let p{7-4} = c;
  let p{3-0} = b;
}

def VSLLH : FVecShiftH<0, "vsll.h">;
def VSLLW : FVecShift<1, uimm5, "vsll.w">;
def VSRLH : FVecShiftH<2, "vsrl.h">;
def VSRLW : FVecShift<3, uimm5, "vsrl.w">;
def VSRAH : FVecShiftH<4, "vsra.h">;
def VSRAW : FVecShift<5, uimm5, "vsra.w">;

def VDUPB  : FVecMove<0, (outs VR:$d), (ins GPR:$a), "vdup.b\t$d, $a">;
def VDUPH  : FVecMove<1, (outs VR:$d), (ins GPR:$a), "vdup.h\t$d, $a">;
def VDUPW  : FVecMove<2, (outs VR:$d), (ins GPR:$a), "vdup.w\t$d, $a">;
def VDUPLW : FVecLane<3, (outs VR:$d), (ins VR:$a, uimm2:$lane),
                      "vdupl.w\t$d, $a, $lane">;
let Constraints = "$src = $d" in
def VINSW  : FVecLane<4, (outs VR:$d), (ins VR:$src, uimm2:$lane, GPR:$a),
                      "vins.w\t$d, $lane, $a">;
def VGETW  : FVecLane<5, (outs GPR:$d), (ins VR:$a, uimm2:$lane),
                      "vget.w\t$d, $a, $lane">;
def VMSKB  : FVecMove<6, (outs GPR:$d), (ins VR:$a), "vmsk.b\t$d, $a">;

// Loads and stores. The displacement has 12 bits after a general register and
// 13 bits after %sp.
def simm12 : C33ImmLeaf<"SImm12", [{ return isInt<12>(Imm); }]>;
def simm13 : C33ImmLeaf<"SImm13", [{ return isInt<13>(Imm); }]>;

multiclass VecMem<bits<2> width, string size> {
  let mayLoad = 1 in {
  def LD_RB : FVec<{0b10, width}, (outs VR:$d), (ins GPR:$a, simm12:$disp),
                   "vld." # size # "\t$d, [${a}+${disp}]"> {
    bits<12> disp;
    let p{12} = 0;
    let p{11-0} = disp;
  }
  let Constraints = "$a = $wb" in
  def LD_RBI : FVec<{0b10, width}, (outs VR:$d, GPR:$wb),
                    (ins GPR:$a, simm12:$disp),
                    "vld." # size # "\t$d, [$a]+$disp"> {
    bits<12> disp;
    let p{12} = 1;
    let p{11-0} = disp;
    let DecoderMethod = "decodeVecPostInc<true>";
  }
  }
  let mayStore = 1 in {
  def ST_RB : FVec<{0b11, width}, (outs), (ins VR:$d, GPR:$a, simm12:$disp),
                   "vst." # size # "\t[${a}+${disp}], $d"> {
    bits<12> disp;
    let p{12} = 0;
    let p{11-0} = disp;
  }
  let Constraints = "$a = $wb" in
  def ST_RBI : FVec<{0b11, width}, (outs GPR:$wb),
                    (ins VR:$d, GPR:$a, simm12:$disp),
                    "vst." # size # "\t[$a]+$disp, $d"> {
    bits<12> disp;
    let p{12} = 1;
    let p{11-0} = disp;
    let DecoderMethod = "decodeVecPostInc<false>";
  }
  }
  def : InstAlias<"vld." # size # "\t$d, [$a]",
                  (!cast<Instruction>(NAME # "LD_RB") VR:$d, GPR:$a, 0)>;
  def : InstAlias<"vst." # size # "\t[$a], $d",
                  (!cast<Instruction>(NAME # "ST_RB") VR:$d, GPR:$a, 0)>;
  let mayLoad = 1 in
  def LD_SP : FVec<11, (outs VR:$d), (ins SPRegClass:$sp, simm13:$disp),
                     "vld." # size # "\t$d, [${sp}+${disp}]"> {
    bits<0> sp;
    bits<13> disp;
    let a = {0b00, width};
    let p = disp;
  }
  let mayStore = 1 in
  def ST_SP : FVec<15, (outs), (ins VR:$d, SPRegClass:$sp, simm13:$disp),
                     "vst." # size # "\t[${sp}+${disp}], $d"> {
    bits<0> sp;
    bits<13> disp;
    let a = {0b00, width};
    let p = disp;
  }
  def : InstAlias<"vld." # size # "\t$d, [$sp]",
                  (!cast<Instruction>(NAME # "LD_SP") VR:$d, SPRegClass:$sp, 0)>;
  def : InstAlias<"vst." # size # "\t[$sp], $d",
                  (!cast<Instruction>(NAME # "ST_SP") VR:$d, SPRegClass:$sp, 0)>;
}
defm VQ : VecMem<0, "q">;
defm VD : VecMem<1, "d">;
defm VW : VecMem<2, "w">;

//===----------------------------------------------------------------------===//
// Pseudos
//===----------------------------------------------------------------------===//

// A base and a displacement; the base can be %sp or a frame object, for
// which C33RegisterInfo.cpp keeps the displacement in range.
def addrv : ComplexPattern<iPTR, 2, "SelectAddrV", [frameindex], []>;

let Predicates = [HasMMU], hasSideEffects = 0, Size = 4 in {
// Keep a double in DPR, including across calls. Only the final encoding
// of lane 1 uses the enclosing vector register.
let Constraints = "$src = $d" in
def DINSHI : C33Pseudo<(outs DPR:$d), (ins DPR:$src, GPR:$hi)>;
def DGETHI : C33Pseudo<(outs GPR:$hi), (ins DPR:$d)>;
let mayLoad = 1 in {
def FLDS : C33Pseudo<(outs FPR:$d), (ins memri:$addr),
                     [(set FPR:$d, (load addrv:$addr))]>;
def FLDD : C33Pseudo<(outs DPR:$d), (ins memri:$addr),
                     [(set DPR:$d, (load addrv:$addr))]>;
def VLDQ : C33Pseudo<(outs VR:$d), (ins memri:$addr)>;
def VLDD : C33Pseudo<(outs VR:$d), (ins memri:$addr)>;
def VLDW : C33Pseudo<(outs VR:$d), (ins memri:$addr)>;
}
let mayStore = 1 in {
def FSTS : C33Pseudo<(outs), (ins FPR:$d, memri:$addr),
                     [(store FPR:$d, addrv:$addr)]>;
def FSTD : C33Pseudo<(outs), (ins DPR:$d, memri:$addr),
                     [(store DPR:$d, addrv:$addr)]>;
def VSTQ : C33Pseudo<(outs), (ins VR:$d, memri:$addr)>;
def VSTD : C33Pseudo<(outs), (ins VR:$d, memri:$addr)>;
def VSTW : C33Pseudo<(outs), (ins VR:$d, memri:$addr)>;
}
// A register of zeros or ones: vxor or vceq.b with one register.
let isReMaterializable = 1, isAsCheapAsAMove = 1 in {
def VZERO : C33Pseudo<(outs VR:$d), (ins), [(set VR:$d, (v4i32 immAllZerosV))]>;
def VONES : C33Pseudo<(outs VR:$d), (ins), [(set VR:$d, (v4i32 immAllOnesV))]>;
}
}

//===----------------------------------------------------------------------===//
// Patterns
//===----------------------------------------------------------------------===//

def SDT_C33V2 : SDTypeProfile<1, 2, [SDTCisVec<0>, SDTCisSameAs<0, 1>,
                                     SDTCisSameAs<0, 2>]>;
def SDT_C33VCmp : SDTypeProfile<1, 2, [SDTCisVec<0>, SDTCisInt<0>,
                                       SDTCisSameAs<1, 2>,
                                       SDTCisSameNumEltsAs<0, 1>]>;
def SDT_C33VShift : SDTypeProfile<1, 2, [SDTCisVec<0>, SDTCisSameAs<0, 1>,
                                         SDTCisVT<2, i32>]>;
// Comparisons with an instruction: greater is unsigned for bytes.
def C33vceq  : SDNode<"C33ISD::VCEQ", SDT_C33VCmp, [SDNPCommutative]>;
def C33vcgt  : SDNode<"C33ISD::VCGT", SDT_C33VCmp>;
def C33vcge  : SDNode<"C33ISD::VCGE", SDT_C33VCmp>;
def C33vfmin : SDNode<"C33ISD::VFMIN", SDT_C33V2>;
def C33vfmax : SDNode<"C33ISD::VFMAX", SDT_C33V2>;
def C33vzipl : SDNode<"C33ISD::VZIPL", SDT_C33V2>;
def C33vziph : SDNode<"C33ISD::VZIPH", SDT_C33V2>;
def C33vzipld : SDNode<"C33ISD::VZIPLD", SDT_C33V2>;
def C33vziphd : SDNode<"C33ISD::VZIPHD", SDT_C33V2>;
def C33vuzp  : SDNode<"C33ISD::VUZP", SDT_C33V2>;
// (a * b + a) >> 8 for bytes.
def C33vmula : SDNode<"C33ISD::VMULA", SDT_C33V2>;
def C33vpack : SDNode<"C33ISD::VPACK",
                      SDTypeProfile<1, 2, [SDTCisVec<0>, SDTCisVec<1>,
                                           SDTCisSameAs<1, 2>]>>;
def C33vtbl  : SDNode<"C33ISD::VTBL",
                      SDTypeProfile<1, 3, [SDTCisVT<0, v16i8>,
                                           SDTCisSameAs<0, 1>,
                                           SDTCisSameAs<0, 2>,
                                           SDTCisSameAs<0, 3>]>>;
def C33valign : SDNode<"C33ISD::VALIGN",
                       SDTypeProfile<1, 3, [SDTCisVT<0, v16i8>,
                                            SDTCisSameAs<0, 1>,
                                            SDTCisSameAs<0, 2>,
                                            SDTCisVT<3, i32>]>>;
def C33vsll  : SDNode<"C33ISD::VSLL", SDT_C33VShift>;
def C33vsrl  : SDNode<"C33ISD::VSRL", SDT_C33VShift>;
def C33vsra  : SDNode<"C33ISD::VSRA", SDT_C33VShift>;
def C33vdup  : SDNode<"C33ISD::VDUP",
                      SDTypeProfile<1, 1, [SDTCisVec<0>, SDTCisVT<1, i32>]>>;
def C33vdupl : SDNode<"C33ISD::VDUPL", SDT_C33VShift>;
// Eight bytes to and from the low half.
def C33vldd  : SDNode<"C33ISD::VLDD",
                      SDTypeProfile<1, 1, [SDTCisVT<0, v4i32>, SDTCisPtrTy<1>]>,
                      [SDNPHasChain, SDNPMayLoad, SDNPMemOperand]>;
def C33vstd  : SDNode<"C33ISD::VSTD",
                      SDTypeProfile<0, 2, [SDTCisVT<0, v4i32>, SDTCisPtrTy<1>]>,
                      [SDNPHasChain, SDNPMayStore, SDNPMemOperand]>;

defvar VecTypes = [v16i8, v8i16, v4i32, v4f32];

let Predicates = [HasMMU] in {
foreach T = VecTypes in {
  foreach S = VecTypes in
    if !ne(!cast<string>(T), !cast<string>(S)) then
      def : Pat<(T (bitconvert (S VR:$a))), (T VR:$a)>;
  def : Pat<(T (load addrv:$m)), (VLDQ addrv:$m)>;
  def : Pat<(store (T VR:$v), addrv:$m), (VSTQ VR:$v, addrv:$m)>;
}
def : Pat<(C33vldd addrv:$m), (VLDD addrv:$m)>;
def : Pat<(C33vstd VR:$v, addrv:$m), (VSTD VR:$v, addrv:$m)>;
def : Pat<(v4i32 (scalar_to_vector (i32 (load addrv:$m)))), (VLDW addrv:$m)>;
def : Pat<(v4i32 (scalar_to_vector GPR:$a)), (VDUPW GPR:$a)>;
def : Pat<(store (i32 (extractelt (v4i32 VR:$v), 0)), addrv:$m),
          (VSTW VR:$v, addrv:$m)>;

class VPat3<ValueType T, SDPatternOperator op, Instruction I>
    : Pat<(T (op (T VR:$a), (T VR:$b))), (I VR:$a, VR:$b)>;
def : VPat3<v16i8, add, VADDB>;
def : VPat3<v8i16, add, VADDH>;
def : VPat3<v4i32, add, VADDW>;
def : VPat3<v16i8, sub, VSUBB>;
def : VPat3<v8i16, sub, VSUBH>;
def : VPat3<v4i32, sub, VSUBW>;
def : VPat3<v8i16, mul, VMULH>;
def : VPat3<v16i8, umin, VMINB>;
def : VPat3<v8i16, smin, VMINH>;
def : VPat3<v4i32, smin, VMINW>;
def : VPat3<v16i8, umax, VMAXB>;
def : VPat3<v8i16, smax, VMAXH>;
def : VPat3<v4i32, smax, VMAXW>;
def : VPat3<v16i8, uaddsat, VADDSB>;
def : VPat3<v16i8, usubsat, VSUBSB>;
def : VPat3<v4f32, fadd, VFADDS>;
def : VPat3<v4f32, fsub, VFSUBS>;
def : VPat3<v4f32, fmul, VFMULS>;
def : VPat3<v4f32, C33vfmin, VFMINS>;
def : VPat3<v4f32, C33vfmax, VFMAXS>;
def : VPat3<v16i8, C33vzipl, VZIPLB>;
def : VPat3<v8i16, C33vzipl, VZIPLH>;
def : VPat3<v4i32, C33vzipl, VZIPLW>;
def : VPat3<v4i32, C33vzipld, VZIPLD>;
def : VPat3<v16i8, C33vziph, VZIPHB>;
def : VPat3<v8i16, C33vziph, VZIPHH>;
def : VPat3<v4i32, C33vziph, VZIPHW>;
def : VPat3<v4i32, C33vziphd, VZIPHD>;
def : VPat3<v16i8, C33vuzp, VUZPB>;
def : VPat3<v8i16, C33vuzp, VUZPH>;
def : VPat3<v16i8, C33vmula, VMULAB>;

class VPatCmp<ValueType T, ValueType S, SDPatternOperator op, Instruction I>
    : Pat<(T (op (S VR:$a), (S VR:$b))), (I VR:$a, VR:$b)>;
def : VPatCmp<v16i8, v16i8, C33vceq, VCEQB>;
def : VPatCmp<v8i16, v8i16, C33vceq, VCEQH>;
def : VPatCmp<v4i32, v4i32, C33vceq, VCEQW>;
def : VPatCmp<v4i32, v4f32, C33vceq, VFCEQS>;
def : VPatCmp<v16i8, v16i8, C33vcgt, VCGTB>;
def : VPatCmp<v8i16, v8i16, C33vcgt, VCGTH>;
def : VPatCmp<v4i32, v4i32, C33vcgt, VCGTW>;
def : VPatCmp<v4i32, v4f32, C33vcgt, VFCGTS>;
def : VPatCmp<v4i32, v4f32, C33vcge, VFCGES>;
def : VPatCmp<v8i16, v4i32, C33vpack, VPACKH>;
def : VPatCmp<v16i8, v8i16, C33vpack, VPACKB>;

// a < b ? a : b, and the same with the operands of the select exchanged.
def : Pat<(v4f32 (vselect (v4i32 (C33vcgt VR:$b, VR:$a)), VR:$a, VR:$b)),
          (VFMINS VR:$a, VR:$b)>;
def : Pat<(v4f32 (vselect (v4i32 (C33vcgt VR:$a, VR:$b)), VR:$a, VR:$b)),
          (VFMAXS VR:$a, VR:$b)>;

foreach T = [v16i8, v8i16, v4i32] in {
  def : VPat3<T, and, VAND>;
  def : VPat3<T, or, VOR>;
  def : VPat3<T, xor, VXOR>;
  def : Pat<(T (and VR:$a, (vnot VR:$b))), (VANDN VR:$a, VR:$b)>;
  def : Pat<(T (or (and VR:$a, VR:$c), (and VR:$b, (vnot VR:$c)))),
            (VSEL VR:$a, VR:$b, VR:$c)>;
  def : Pat<(T (vselect (T VR:$c), VR:$a, VR:$b)), (VSEL VR:$a, VR:$b, VR:$c)>;
}
def : Pat<(v4f32 (vselect (v4i32 VR:$c), VR:$a, VR:$b)),
          (VSEL VR:$a, VR:$b, VR:$c)>;
// (a ^ b) & c ^ b, which the combiner makes of the same select.
def : Pat<(v4i32 (xor (and (xor VR:$a, VR:$b), VR:$c), VR:$b)),
          (VSEL VR:$a, VR:$b, VR:$c)>;

def : Pat<(v4f32 (sint_to_fp (v4i32 VR:$a))), (VITOFS VR:$a)>;
def : Pat<(v4i32 (fp_to_sint (v4f32 VR:$a))), (VFTOIS VR:$a)>;

def : Pat<(v8i16 (C33vsll VR:$a, uimm4:$n)), (VSLLH VR:$a, uimm4:$n)>;
def : Pat<(v8i16 (C33vsrl VR:$a, uimm4:$n)), (VSRLH VR:$a, uimm4:$n)>;
def : Pat<(v8i16 (C33vsra VR:$a, uimm4:$n)), (VSRAH VR:$a, uimm4:$n)>;
def : Pat<(v4i32 (C33vsll VR:$a, uimm5:$n)), (VSLLW VR:$a, uimm5:$n)>;
def : Pat<(v4i32 (C33vsrl VR:$a, uimm5:$n)), (VSRLW VR:$a, uimm5:$n)>;
def : Pat<(v4i32 (C33vsra VR:$a, uimm5:$n)), (VSRAW VR:$a, uimm5:$n)>;

def : Pat<(v16i8 (C33vdup GPR:$a)), (VDUPB GPR:$a)>;
def : Pat<(v8i16 (C33vdup GPR:$a)), (VDUPH GPR:$a)>;
def : Pat<(v4i32 (C33vdup GPR:$a)), (VDUPW GPR:$a)>;
def : Pat<(v4i32 (C33vdupl VR:$a, uimm2:$l)), (VDUPLW VR:$a, uimm2:$l)>;
def : Pat<(v4i32 (insertelt VR:$v, GPR:$a, uimm2:$l)),
          (VINSW VR:$v, uimm2:$l, GPR:$a)>;
def : Pat<(i32 (extractelt (v4i32 VR:$v), uimm2:$l)),
          (VGETW VR:$v, uimm2:$l)>;
def : Pat<(v16i8 (C33vtbl VR:$a, VR:$b, VR:$c)), (VTBL VR:$a, VR:$b, VR:$c)>;
def : Pat<(v16i8 (C33valign VR:$a, VR:$b, uimm4:$c)),
          (VALIGN VR:$a, VR:$b, uimm4:$c)>;
}
