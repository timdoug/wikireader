//===-- C33BaseInfo.h - Top level definitions for C33 MC ------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Relocation operators, fixup kinds and the arithmetic of ext prefixes,
// shared by the code generator, the assembler and the disassembler.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C33_MCTARGETDESC_C33BASEINFO_H
#define LLVM_LIB_TARGET_C33_MCTARGETDESC_C33BASEINFO_H

#include "llvm/MC/MCFixup.h"
#include "llvm/Support/MathExtras.h"
#include <cstdint>

namespace llvm {
namespace C33 {

// The relocation operators of EPSON's assembler.  An ext prefix holds 13
// bits, so a 32-bit value is split into H (bits 31:19), M (18:6) and the L
// (5:0) of the instruction itself; R* are the same split of a PC-relative
// displacement; doff_hi/doff_lo split a 26-bit offset from __dp.
enum Specifier : uint16_t {
  S_None = 0,
  S_H,       // sym@h
  S_M,       // sym@m
  S_L,       // sym@l
  S_RH,      // sym@rh
  S_RM,      // sym@rm
  S_RL,      // sym@rl
  S_AH,      // sym@ah
  S_AL,      // sym@al
  S_DOFF_HI, // doff_hi(sym)
  S_DOFF_LO, // doff_lo(sym)
  S_DPOFF_H, // dpoff_h(sym)
  S_DPOFF_M, // dpoff_m(sym)
  S_DPOFF_L, // dpoff_l(sym)
  S_DPREL,    // dprel(sym): sym's byte offset from __dp
  S_FUNCDESC, // funcdesc(sym): the address of sym's canonical descriptor
  S_TLSLE,    // tlsle(sym): sym's offset from the thread pointer, local exec
  S_TLSIE,    // tlsie(sym): the same, resolved at load time (initial exec)
  S_TLSMOD,   // tlsmod(sym): the module index of sym's TLS block
  S_TLSOFF,   // tlsoff(sym): sym's offset in its module's TLS block
};

// A specifier of a data word, which always leaves a relocation.
inline bool isDataSpecifier(uint16_t S) {
  return S == S_DPREL || S == S_FUNCDESC || S == S_TLSLE || S == S_TLSIE || S == S_TLSMOD ||
         S == S_TLSOFF;
}

enum FixupKind : uint16_t {
  // The imm13 of an ext.
  fixup_c33_h = FirstTargetFixupKind,
  fixup_c33_m,
  fixup_c33_ah,
  fixup_c33_al,
  fixup_c33_dh,
  fixup_c33_dl,
  fixup_c33_dph,
  fixup_c33_dpm,
  // PC-relative: the ext words and sign8 of a branch, jump or call.
  fixup_c33_rh,
  fixup_c33_rm,
  fixup_c33_rl,
  // The sign6 of ld.w %rd,sym@l.
  fixup_c33_l,
  // The imm6 of add or sub, dpoff_l(sym).
  fixup_c33_dpl,

  fixup_c33_invalid,
  NumTargetFixupKinds = fixup_c33_invalid - FirstTargetFixupKind
};

// The kinds of FDPIC pool entry: a word holding an address, a function's
// descriptor or a TLS offset, or the pair {tlsmod(sym), tlsoff(sym)} that
// __tls_get_addr takes.
// C33 Linux ELF: a variable larger than this is in .ldata or .lbss, past the
// reach of [%r15] with two ext words (gcc/ABI.md; the GCC option
// -mlarge-data-threshold).
constexpr uint64_t LargeDataThreshold = 65536;

enum PoolKind : unsigned {
  POOL_ADDR,
  POOL_FUNCDESC,
  POOL_TLSLE,
  POOL_TLSIE,
  POOL_TLSGD,
};

// Condition codes, in the order of the jrcc instructions.
enum CondCode : unsigned {
  COND_GT,
  COND_GE,
  COND_LT,
  COND_LE,
  COND_UGT,
  COND_UGE,
  COND_ULT,
  COND_ULE,
  COND_EQ,
  COND_NE,
  COND_INVALID
};

// The ext words that widen a sign6 or imm6 operand to a value: none, one
// (19 bits) or two (32 bits).  A signed operand sign-extends a 19-bit value
// from bit 18; an unsigned one zero-extends it.
inline unsigned extWordsForImm6(int64_t V, bool Signed) {
  if (Signed ? isInt<6>(V) : isUInt<6>(V))
    return 0;
  if (Signed ? isInt<19>(V) : isUInt<19>(V))
    return 1;
  return 2;
}

// The imm13 fields and the low six bits of a 32-bit value: ext Hi, ext Mid,
// insn Lo.  With one ext, Mid is the only prefix.
inline uint32_t immHi13(uint32_t V) { return (V >> 19) & 0x1fff; }
inline uint32_t immMid13(uint32_t V) { return (V >> 6) & 0x1fff; }
inline uint32_t immLo6(uint32_t V) { return V & 0x3f; }

// The ext words for a [%rb] displacement, which the ext words zero-extend:
// 13 bits with one, 26 with two.
inline unsigned extWordsForDisp(uint32_t D) {
  if (D == 0)
    return 0;
  if (isUInt<13>(D))
    return 1;
  return 2;
}

// An ext word.
inline uint16_t extWord(uint32_t Imm13) { return 0xc000 | (Imm13 & 0x1fff); }

} // namespace C33
} // namespace llvm

#endif // LLVM_LIB_TARGET_C33_MCTARGETDESC_C33BASEINFO_H
