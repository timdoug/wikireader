/* SPDX-License-Identifier: GPL-2.0 */
#include <asm/page.h>
#include <asm/thread_info.h>
#include <uapi/asm/tls.h>
#include <asm/iram.h>
#ifdef CONFIG_MMU
/*
 * The kernel runs at PAGE_OFFSET and is loaded at its physical address;
 * the loader enters _start there, with translation off.
 */
#define LOAD_OFFSET (PAGE_OFFSET - PHYS_OFFSET)
#endif
#include <asm-generic/vmlinux.lds.h>

#if defined(CONFIG_MMU) && defined(CONFIG_CC_IS_GCC)
OUTPUT_FORMAT("elf32-c33linux")
#else
OUTPUT_FORMAT("elf32-c33")
#endif
OUTPUT_ARCH(c33)
#ifdef CONFIG_MMU
ENTRY(c33_physical_start)
#else
ENTRY(_start)
#endif

jiffies = jiffies_64;
#ifdef CONFIG_MMU
c33_physical_start = _start - LOAD_OFFSET;
#else
c33_current_tls = C33_TLS_SLOT_ADDRESS;
#endif

SECTIONS
{
	. = CONFIG_C33_KERNEL_START + LOAD_OFFSET;
	__dp = PAGE_OFFSET;

	_text = .;
	_stext = .;
	HEAD_TEXT_SECTION

	/*
	 * A0 RAM (asm/iram.h): the hot code and data, linked where they run,
	 * carried here and copied into place by head.S.  They come before
	 * .text and .data so that their lists, made from profiles by
	 * linux/a0-hot.py, claim those input sections first.  .a0.data ends
	 * with a word of its own so that it has contents to copy even when
	 * everything listed is zero-initialised.
	 */
#ifdef CONFIG_MMU
	/*
	 * A0 RAM lies in user space on the extended core: what is listed for
	 * it stays in place in the image.
	 */
	. = ALIGN(4);
	.a0.text : AT(ADDR(.a0.text) - LOAD_OFFSET) {
		__a0_text_start = .;
		__iram_text_start = .;
		*(.iram.text)
		__iram_text_end = .;
#include "a0-text.lds"
		. = ALIGN(4);
		__a0_text_end = .;
	}
	.a0.data : AT(ADDR(.a0.data) - LOAD_OFFSET) {
		__a0_data_start = .;
#include "a0-data.lds"
		LONG(0)
		. = ALIGN(4);
		__a0_data_end = .;
	}
	__a0_text_load = __a0_text_start;
	__a0_data_load = __a0_data_start;
#else
	. = ALIGN(4);
	__a0_text_load = .;
	.a0.text C33_A0_CODE_START : AT(__a0_text_load) {
		__a0_text_start = .;
		__iram_text_start = .;
		*(.iram.text)
		__iram_text_end = .;
#include "a0-text.lds"
		. = ALIGN(4);
		__a0_text_end = .;
	}
	__a0_data_load = __a0_text_load + SIZEOF(.a0.text);
	.a0.data C33_A0_DATA_START : AT(__a0_data_load) {
		__a0_data_start = .;
#include "a0-data.lds"
		LONG(0)
		. = ALIGN(4);
		__a0_data_end = .;
	}
	. = __a0_data_load + SIZEOF(.a0.data);
	ASSERT(__a0_text_end <= C33_A0_CODE_END, "A0 RAM's code is too big")
	ASSERT(__a0_data_end <= C33_A0_DATA_END, "A0 RAM's data is too big")
#endif

	/* Loaded where it runs again, as everything after it is. */
	.text : AT(ADDR(.text) - LOAD_OFFSET) {
		/*
		 * S1C33 scall has a finite PC-relative range.  Keep cold text
		 * between ordinary text and init text instead of at the start of
		 * the image, so both sets of callers remain in range as the kernel
		 * grows.
		 */
		ALIGN_FUNCTION();
		*(.text.asan.* .text.tsan.*)
		*(.text.unknown .text.unknown.*)
		TEXT_SPLIT
		. = ALIGN(PAGE_SIZE);
		TEXT_HOT
		*(TEXT_MAIN .text.fixup)
		NOINSTR_TEXT
		*(.ref.text)
		TEXT_UNLIKELY
		SCHED_TEXT
		LOCK_TEXT
		IRQENTRY_TEXT
		SOFTIRQENTRY_TEXT
	} = 0
	_etext = .;

	EXCEPTION_TABLE(4)
	. = ALIGN(1024);
	.vectors : AT(ADDR(.vectors) - LOAD_OFFSET) { KEEP(*(.vectors)) }

	. = ALIGN(PAGE_SIZE);
	__init_begin = .;
	INIT_TEXT_SECTION(PAGE_SIZE)
	INIT_DATA_SECTION(PAGE_SIZE)
	PERCPU_SECTION(4)
	__init_end = .;

	_sdata = .;
	RO_DATA(PAGE_SIZE)
	RW_DATA(4, PAGE_SIZE, THREAD_SIZE)
	_edata = .;

	BSS_SECTION(0, 0, 0)
	_end = .;

	STABS_DEBUG
	DWARF_DEBUG
	MODINFO
	ELF_DETAILS
	DISCARDS
}
