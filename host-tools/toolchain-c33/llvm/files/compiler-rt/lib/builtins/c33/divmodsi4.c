//===-- c33/divmodsi4.c - C33 PE core: a / b and a % b, signed ---===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The magnitudes divide in udivsi3.S.
//
//===----------------------------------------------------------------------===//

#include "../int_lib.h"

COMPILER_RT_ABI si_int __divmodsi4(si_int a, si_int b, si_int *rem) {
  su_int r;
  su_int q = __udivmodsi4(a < 0 ? -(su_int)a : (su_int)a,
                          b < 0 ? -(su_int)b : (su_int)b, &r);
  *rem = a < 0 ? -(si_int)r : (si_int)r;
  return (a ^ b) < 0 ? -(si_int)q : (si_int)q;
}
