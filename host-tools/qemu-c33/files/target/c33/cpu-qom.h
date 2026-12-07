/*
 * QEMU Epson C33 CPU QOM header (target agnostic)
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef QEMU_C33_CPU_QOM_H
#define QEMU_C33_CPU_QOM_H

#include "hw/core/cpu.h"

#define TYPE_C33_CPU "c33-cpu"

OBJECT_DECLARE_CPU_TYPE(C33CPU, C33CPUClass, C33_CPU)

#define C33_CPU_TYPE_SUFFIX "-" TYPE_C33_CPU
#define C33_CPU_TYPE_NAME(model) model C33_CPU_TYPE_SUFFIX

#endif
