/*
 * linux/arch/c33/include/asm/processor.h and asm/elf.h:
 * TASK_SIZE               (0x80000000UL)
 * TASK_UNMAPPED_BASE      PAGE_ALIGN(TASK_SIZE / 3)
 * ELF_ET_DYN_BASE         (TASK_SIZE / 3 * 2), page-aligned by the loader
 */
#define TASK_UNMAPPED_BASE      0x2aaab000

#define ELF_ET_DYN_BASE         0x55555000

#include "../generic/target_mman.h"
