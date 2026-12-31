//===-- C33CallingConv.td - C33 calling convention ---------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Epson's C33 convention and the C33ext hard-float convention (gcc/ABI.md).
// On C33ext the first eight named FP values use independent SIMD slots.
// Arguments are assigned in C33ISelLowering.cpp: a multi-word argument may
// run past %r9, a double that would start in %r9 goes on the stack instead,
// and an argument is never split between registers and the stack.
//
//===----------------------------------------------------------------------===//

// A scalar FP result on C33ext occupies the low lane of %v0.
def RetCC_C33 : CallingConv<[
  CCIfType<[f32], CCAssignToReg<[S0]>>,
  CCIfType<[f64], CCAssignToReg<[D0]>>,
  CCIfType<[i8, i16], CCPromoteToType<i32>>,
  CCIfType<[i32], CCAssignToReg<[R4, R5]>>
]>;

// %r0-%r3 are preserved.
def CSR_C33 : CalleeSavedRegs<(add R0, R1, R2, R3)>;
// Saving a whole SIMD register also preserves its scalar aliases.
def CSR_C33Ext : CalleeSavedRegs<(add CSR_C33, V8, V9, V10, V11)>;
// Linux ELF functions in the same module also preserve the data pointer.
def CSR_C33Ext_DP : CalleeSavedRegs<(add CSR_C33Ext, R15)>;
