//===-- c33/modsi3.c - C33 PE core: a % b, signed ---===//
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

COMPILER_RT_ABI su_int __umodsi3(su_int a, su_int b);

// The remainder takes the sign of a.
COMPILER_RT_ABI si_int __modsi3(si_int a, si_int b) {
  su_int r = __umodsi3(a < 0 ? -(su_int)a : (su_int)a,
                       b < 0 ? -(su_int)b : (su_int)b);
  return a < 0 ? -(si_int)r : (si_int)r;
}
