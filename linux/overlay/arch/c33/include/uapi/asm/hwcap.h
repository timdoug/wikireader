/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_ASM_C33_HWCAP_H
#define _UAPI_ASM_C33_HWCAP_H

/* AT_HWCAP for the extended C33 instruction set. */
#define HWCAP_C33_ALIGN	(1U << 0)
#define HWCAP_C33_FILL	(1U << 1)
#define HWCAP_C33_COPY	(1U << 2)
#define HWCAP_C33_COPYU	(1U << 3)
#define HWCAP_C33_PIXEL	(1U << 4)
#define HWCAP_C33_DIVREM	(1U << 5)
#define HWCAP_C33_BINARY32	(1U << 6)
#define HWCAP_C33_PACK565	(1U << 7)
#define HWCAP_C33_CRC32		(1U << 8)
#define HWCAP_C33_COPY565	(1U << 9)
#define HWCAP_C33_ZCOUNT	(1U << 10)

#endif
