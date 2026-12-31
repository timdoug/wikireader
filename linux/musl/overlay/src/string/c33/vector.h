/* Vector instructions of the extended core (kv260/MMU.md 8.12) for GNU
 * as. The operands are register numbers. */
	.macro	vpair	p, group, a, d
	.short	0xc000|((\p)&0x1fff), 0xf000|(\group)<<8|(\a)<<4|(\d)
	.endm
/* Loads and stores at [%rb+imm]. */
	.macro	vld.q	d, b, imm=0
	vpair	(\imm)&0xfff, 8, \b, \d
	.endm
	.macro	vld.d	d, b, imm=0
	vpair	(\imm)&0xfff, 9, \b, \d
	.endm
	.macro	vld.w	d, b, imm=0
	vpair	(\imm)&0xfff, 10, \b, \d
	.endm
	.macro	vst.q	b, imm, d
	vpair	(\imm)&0xfff, 12, \b, \d
	.endm
	.macro	vst.d	b, imm, d
	vpair	(\imm)&0xfff, 13, \b, \d
	.endm
	.macro	vst.w	b, imm, d
	vpair	(\imm)&0xfff, 14, \b, \d
	.endm
/* Sixteen bytes at [%rb], then %rb plus 16. */
	.macro	vld.q.inc	d, b
	vpair	0x1010, 8, \b, \d
	.endm
	.macro	vst.q.inc	b, d
	vpair	0x1010, 12, \b, \d
	.endm
	.macro	vceq.b	d, a, b
	vpair	12<<4|(\b), 0, \a, \d
	.endm
	.macro	vmin.b	d, a, b
	vpair	16<<4|(\b), 0, \a, \d
	.endm
	.macro	vxor	d, a, b
	vpair	38<<4|(\b), 0, \a, \d
	.endm
/* The low byte of a general register in every lane. */
	.macro	vdup.b	d, r
	vpair	0, 3, \r, \d
	.endm
/* The high bit of each byte to bits 0-15 of a general register. */
	.macro	vmsk.b	r, a
	vpair	6<<4, 3, \a, \r
	.endm
