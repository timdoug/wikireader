/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_BARRIER_H
#define _ASM_C33_BARRIER_H

/*
 * A store enters the store order of the cluster before the storing CPU
 * reads memory again, and every later load on any CPU returns it. The
 * generic compiler barriers are sufficient.
 */
#include <asm-generic/barrier.h>
#endif
