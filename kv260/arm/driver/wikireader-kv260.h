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

#endif
