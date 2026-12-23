/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * The user interface of the wikireader-kv260 driver beyond read, write,
 * poll and mmap (wikireader-kv260.c).
 */
#ifndef WIKIREADER_KV260_H
#define WIKIREADER_KV260_H

#include <linux/ioctl.h>
#include <linux/types.h>

/*
 * A range of guest RAM as a dma-buf, for a display controller to scan out:
 * offset and size are page-aligned and lie in guest RAM, and the dma-buf
 * file descriptor, opened with O_CLOEXEC, is returned in fd. With the
 * block map enabled, only the contiguous tail (always including the top
 * 2 MiB) can be exported. Other ranges return EOPNOTSUPP. The guest
 * writes the range through the machine's caches, so the fabric must write
 * the range through to memory (the write-through range registers of
 * kv260_c33_linux.sv) for a reader of the dma-buf to see the stores.
 */
struct wikireader_dmabuf {
	__u64 offset;
	__u64 size;
	__s32 fd;
	__u32 flags;	/* zero */
};

#define WIKIREADER_IOC_DMABUF	_IOWR('W', 1, struct wikireader_dmabuf)

/*
 * Synchronous read through the C33 cache window. Offset is relative
 * to the start of guest RAM. Both offset and size must be multiples
 * of 16. The daemon must own the window throughout the call (reset,
 * forwarding held with an empty slot, or handling a forwarded store).
 * Drivers without a suitable DMA channel return EOPNOTSUPP.
 */
struct wikireader_read_window {
	__aligned_u64 user;
	__u32 offset;
	__u32 size;
};

#define WIKIREADER_WINDOW_MAX	65536u
#define WIKIREADER_IOC_READ_WINDOW _IOW('W', 2, struct wikireader_read_window)

#endif
