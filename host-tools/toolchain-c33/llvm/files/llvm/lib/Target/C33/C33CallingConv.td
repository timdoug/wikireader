//===-- C33CallingConv.td - C33 calling convention ---------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The convention of EPSON's GCC (host-tools/toolchain-c33/gcc/ABI.md).
// Arguments are assigned in C33ISelLowering.cpp: a multi-word argument may
// run past %r9, a double that would start in %r9 goes on the stack instead,
// and an argument is never split between registers and the stack.
//
//===----------------------------------------------------------------------===//

// A result in %r4, or %r4:%r5.
def RetCC_C33 : CallingConv<[
  CCIfType<[i8, i16], CCPromoteToType<i32>>,
  CCIfType<[i32], CCAssignToReg<[R4, R5]>>
]>;

// %r0-%r3 are preserved.
def CSR_C33 : CalleeSavedRegs<(add R0, R1, R2, R3)>;
// C33 Linux ELF: so is %r15, by a function in the same module as the caller.
def CSR_C33_DP : CalleeSavedRegs<(add R0, R1, R2, R3, R15)>;
