/*
 * The memory layout of mmu_test.S, shared with mmu_lockstep.cpp, which
 * builds the page tables. Physical RAM is 4 MiB at address 0, which counts
 * as a region outside RAM for unaligned accesses. The mirror at 0x10000000
 * is RAM, with line transfers.
 */
#ifndef MMU_TEST_H
#define MMU_TEST_H

#define RAM_SIZE	0x400000
#define KCODE		0x1000		/* the kernel part of the program, identity mapped */
#define KSTACK		0x8000
#define KDATA		0x9000		/* variables */
#define LOG		0xa000		/* six words for each exception */
#define FINISH		(KDATA + 0x40)	/* 0x600dc0de once the program is done */
#define FINAL_TEST	(KDATA + 0x44)	/* the last test: 0 none, 1 or 2 a double fault */

#define ROOT1		0x100000
#define L2_1		0x101000
#define ROOT2		0x102000
#define L2_2		0x103000
#define L2_K		0x104000	/* kernel 4 KiB pages at VA 0x00400000 */
#define L2_P		0x105000	/* a leaf past 32 bits, at VA 0x80c00000 */
#define KPAGE_PA	0x300000

/* User pages: VA 0x40000000 + n * 4 KiB at PA 0x200000 + n * 4 KiB. */
#define UVA(n)		(0x40000000+(n)*0x1000)
#define UPA(n)		(0x200000+(n)*0x1000)
#define PG_CODE		0
#define PG_DATA		1
#define PG_STACK2	2
#define PG_HOLE		3
#define PG_STACK	4
#define PG_NOA		5
#define PG_NOD		6
#define PG_DATA3	7
#define PG_RO		8
#define PG_CODE2	9
#define PG_HOLE2	10
#define PG_SUPER	11
#define PG_WONLY	12
#define PG_NOX		13
#define PG_DATA4	14
#define PG_XONLY	15
#define PG_CODE3	16
#define PG_HOLE3	17
#define PG_CODE4	18
#define PG_SUPERX	19
/* Three consecutive mappings for a narrow / wide / narrow source. */
#define PG_MIXED	20
/* RAM with the wide port: two unrelated frames, a hole, RAM, a read-only
   page of RAM, a page outside RAM, and RAM. */
#define PG_SPLIT	24

#define PSR_VE		0x2000
#define PSR_U		0x1000
#define PSR_IE		0x10

#endif
