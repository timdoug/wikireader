// Package c33 implements machine code emission for the Epson C33.
package c33

import (
	"cmd/internal/obj"
	"cmd/internal/objabi"
	"cmd/internal/sys"
	"fmt"
	"internal/abi"
	"math"
)

const (
	REG_R0 = obj.RBaseC33 + iota
	REG_R1
	REG_R2
	REG_R3
	REG_R4
	REG_R5
	REG_R6
	REG_R7
	REG_R8
	REG_R9
	REG_R10
	REG_R11
	REG_R12
	REG_R13
	REG_R14
	REG_R15
	REGSP
	REGPSR
	REGALR
	REGAHR
)

const REGG = REG_R13

const (
	AMOVW = obj.ABaseC33 + obj.A_ARCHSPECIFIC + iota
	AADD
	ASUB
	AAND
	AOR
	AXOR
	ACMP
	ANOPHW
	AINT
	ABEQ
	ABNE
	ABLT
	ABLE
	ABLTU
	ABLEU
	AMOVB
	AMOVBU
	AMOVH
	AMOVHU
	APSRCLR
	AADC
	ASLL
	ASRL
	ASRA
	ARL
	AMLTUW
	AMLTW
)

var Anames = [...]string{
	obj.A_ARCHSPECIFIC: "MOVW", "ADD", "SUB", "AND", "OR", "XOR", "CMP", "NOPHW", "INT",
	"BEQ", "BNE", "BLT", "BLE", "BLTU", "BLEU",
	"MOVB", "MOVBU", "MOVH", "MOVHU", "PSRCLR", "ADC",
	"SLL", "SRL", "SRA", "RL", "MLTUW", "MLTW",
}

func init() {
	obj.RegisterOpcode(obj.ABaseC33, Anames[:])
	obj.RegisterRegister(REG_R0, REGAHR+1, func(reg int) string {
		switch reg {
		case REGSP:
			return "SP"
		case REGPSR:
			return "PSR"
		case REGALR:
			return "ALR"
		case REGAHR:
			return "AHR"
		}
		return fmt.Sprintf("R%d", reg-REG_R0)
	})
}

var Linkc33 = obj.LinkArch{
	Arch:       sys.ArchC33,
	Init:       func(*obj.Link) {},
	Preprocess: preprocess,
	Progedit:   func(*obj.Link, *obj.Prog, obj.ProgAlloc) {},
	Assemble:   assemble,
	DWARFRegisters: map[int16]int16{
		REG_R0: 0, REG_R1: 1, REG_R2: 2, REG_R3: 3,
		REG_R4: 4, REG_R5: 5, REG_R6: 6, REG_R7: 7,
		REG_R8: 8, REG_R9: 9, REG_R10: 10, REG_R11: 11,
		REG_R12: 12, REG_R13: 13, REG_R14: 14, REG_R15: 15,
		REGSP: 16, REGPSR: 19, REGALR: 17, REGAHR: 18,
	},
}

func frame(text *obj.Prog) int64 {
	return text.To.Offset
}

func preprocess(ctxt *obj.Link, sym *obj.LSym, newprog obj.ProgAlloc) {
	text := sym.Func().Text
	size := frame(text)
	if size == 0 && !sym.NoSplit() {
		leaf := true
		for p := text.Link; p != nil; p = p.Link {
			if p.As == obj.ACALL || p.As == obj.ADUFFCOPY || p.As == obj.ADUFFZERO {
				leaf = false
				break
			}
		}
		sym.Set(obj.AttrNoSplit, leaf)
	}
	if size < 0 || size > math.MaxInt32 || size%4 != 0 {
		ctxt.Diag("%s: invalid C33 frame size %d", sym.Name, size)
		return
	}
	sym.Func().Locals = int32(size)
	sym.Func().Args = text.To.Val.(int32)
	prologue := text
	if !sym.NoSplit() {
		prologue = stackSplit(ctxt, sym, newprog, int32(size))
	}
	if size == 0 {
		return
	}
	adjust := func(p *obj.Prog, n int64) {
		p.From.Type = obj.TYPE_CONST
		p.From.Offset = n
		p.To.Type = obj.TYPE_REG
		p.To.Reg = REGSP
	}
	p := obj.Appendp(prologue, newprog)
	p.As = ASUB
	adjust(p, size)
	p.Spadj = int32(size)
	for ; p != nil; p = p.Link {
		if p.As != obj.ARET {
			continue
		}
		// Reuse the RET node so branches to it also restore SP.
		ret := obj.Appendp(p, newprog)
		ret.As = obj.ARET
		ret.To = p.To
		ret.Spadj = int32(size)
		p.As = AADD
		adjust(p, size)
		p.Spadj = -int32(size)
		p = ret
	}
}

func stackSplit(ctxt *obj.Link, sym *obj.LSym, allocate obj.ProgAlloc, size int32) *obj.Prog {
	text := sym.Func().Text
	unsafeStart := ctxt.StartUnsafePoint(text, allocate)
	sp := obj.Appendp(unsafeStart, allocate)
	sp.As = AMOVW
	sp.From = obj.Addr{Type: obj.TYPE_REG, Reg: REGSP}
	sp.To = obj.Addr{Type: obj.TYPE_REG, Reg: REG_R14}
	p := sp
	var underflow *obj.Prog
	if size > abi.StackBig {
		word := obj.Appendp(p, allocate)
		word.As = AMOVW
		word.From.SetConst(int64(size - abi.StackSmall))
		word.To = obj.Addr{Type: obj.TYPE_REG, Reg: REG_R12}
		check := obj.Appendp(word, allocate)
		check.As = ACMP
		check.From, check.To = word.To, sp.To
		underflow = obj.Appendp(check, allocate)
		underflow.As = ABLTU
		underflow.To.Type = obj.TYPE_BRANCH
		p = underflow
	}
	if size > abi.StackSmall {
		p = obj.Appendp(p, allocate)
		p.As = ASUB
		p.From.SetConst(int64(size - abi.StackSmall))
		p.To = sp.To
	}
	p = obj.Appendp(p, allocate)
	p.As = AMOVW
	p.From = obj.Addr{Type: obj.TYPE_MEM, Reg: REGG, Offset: 8} // g.stackguard0
	if sym.CFunc() {
		p.From.Offset = 12 // g.stackguard1
	}
	p.To = obj.Addr{Type: obj.TYPE_REG, Reg: REG_R12}
	cmp := obj.Appendp(p, allocate)
	cmp.As = ACMP
	cmp.From = p.To
	cmp.To = sp.To
	slow := obj.Appendp(cmp, allocate)
	slow.As = ABLEU
	slow.To.Type = obj.TYPE_BRANCH
	resume := ctxt.EndUnsafePoint(slow, allocate, -1)

	// The slow path is reached before the frame is allocated.
	last := resume
	for last.Link != nil {
		last = last.Link
	}
	reset := obj.Appendp(last, allocate)
	reset.As = obj.ANOP
	reset.Spadj = -size
	entryMap := ctxt.EmitEntryStackMap(sym, reset, allocate)
	slowStart := ctxt.StartUnsafePoint(entryMap, allocate)
	slow.To.SetTarget(slowStart)
	if underflow != nil {
		underflow.To.SetTarget(slowStart)
	}
	call := obj.Appendp(slowStart, allocate)
	call.Pos = text.Pos
	call.As = obj.ACALL
	morestack := "runtime.morestack_noctxt"
	if sym.CFunc() {
		morestack = "runtime.morestackc"
	} else if sym.NeedCtxt() {
		morestack = "runtime.morestack"
	}
	call.To = obj.Addr{Type: obj.TYPE_BRANCH, Name: obj.NAME_EXTERN, Sym: ctxt.Lookup(morestack)}
	retry := obj.Appendp(ctxt.EndUnsafePoint(call, allocate, -1), allocate)
	retry.As = obj.AJMP
	retry.To.Type = obj.TYPE_BRANCH
	retry.To.SetTarget(unsafeStart)
	retry.Spadj = size
	return resume
}

func assemble(ctxt *obj.Link, sym *obj.LSym, _ obj.ProgAlloc) {
	text := sym.Func().Text
	if ctxt.Errors != 0 {
		return
	}
	// Instruction sizes are independent of branch displacement. Reserve each
	// branch and fill its two extension words and opcode after layout.
	var branches []*obj.Prog
	enc := encoder{ctxt: ctxt, sym: sym, frame: frame(text)}
	for p := text; p != nil; p = p.Link {
		p.Pc = int64(len(enc.code))
		if p.As == AMOVW && p.To.Type == obj.TYPE_REG && p.To.Reg == REGSP {
			sym.Func().FuncFlag |= abi.FuncFlagSPWrite
		}
		if p.As == obj.ARET && p.To.Type != obj.TYPE_NONE {
			p.As = obj.AJMP
		}
		switch p.As {
		case obj.ACALL:
			if p.To.Type == obj.TYPE_REG && reg(p.To.Reg) {
				sym.R = append(sym.R, obj.Reloc{Off: int32(p.Pc), Type: objabi.R_CALLIND})
				enc.emit(0x0600 | uint16(p.To.Reg-REG_R0))
				continue
			}
			if p.To.Sym == nil || p.To.Offset != 0 {
				ctxt.Diag("%v: unsupported C33 call target", p)
				continue
			}
			// The relocation starts at the first extension word. The ELF
			// linker expands it to one relocation per word of the call.
			sym.R = append(sym.R, obj.Reloc{Off: int32(p.Pc), Siz: 2, Type: objabi.R_C33_CALL, Sym: p.To.Sym})
			enc.emit(0xc000, 0xc000, 0x1c00)
		case obj.AJMP, ABEQ, ABNE, ABLT, ABLE, ABLTU, ABLEU:
			if p.As == obj.AJMP && p.To.Type == obj.TYPE_REG && reg(p.To.Reg) {
				enc.emit(0x0680 | uint16(p.To.Reg-REG_R0))
				continue
			}
			if p.As == obj.AJMP && p.To.Sym != nil && p.To.Offset == 0 {
				sym.R = append(sym.R, obj.Reloc{Off: int32(p.Pc), Siz: 2, Type: objabi.R_C33_JUMP, Sym: p.To.Sym})
				enc.emit(0xc000, 0xc000, 0x1e00)
				continue
			}
			branches = append(branches, p)
			enc.emit(0, 0, 0)
		default:
			enc.instruction(p)
		}
	}
	for _, p := range branches {
		target := p.To.Target()
		if target == nil {
			ctxt.Diag("%v: C33 branches require a local label", p)
			continue
		}
		// Displacement is measured in bytes from the final word of the branch.
		delta := uint32(target.Pc - (p.Pc + 4))
		op := branchOpcode(p.As)
		ctxt.Arch.ByteOrder.PutUint16(enc.code[p.Pc:], ext(delta>>22<<3))
		ctxt.Arch.ByteOrder.PutUint16(enc.code[p.Pc+2:], ext(delta>>9))
		ctxt.Arch.ByteOrder.PutUint16(enc.code[p.Pc+4:], op|uint16(delta>>1&0xff))
	}
	sym.P = enc.code
	sym.Size = int64(len(enc.code))
}

func branchOpcode(as obj.As) uint16 {
	switch as {
	case ABEQ:
		return 0x1800
	case ABNE:
		return 0x1a00
	case ABLT:
		return 0x0c00
	case ABLE:
		return 0x0e00
	case ABLTU:
		return 0x1400
	case ABLEU:
		return 0x1600
	case obj.AJMP:
		return 0x1e00
	}
	panic("invalid C33 branch")
}

type encoder struct {
	ctxt  *obj.Link
	sym   *obj.LSym
	frame int64
	code  []byte
}

func (e *encoder) emit(words ...uint16) {
	for _, word := range words {
		e.code = append(e.code, byte(word), byte(word>>8))
	}
}

func ext(imm uint32) uint16 { return 0xc000 | uint16(imm&0x1fff) }

func (e *encoder) immediate(op, dst uint16, imm uint32) {
	e.emit(ext(imm>>19), ext(imm>>6), op|uint16(imm&63)<<4|dst)
}

func reg(r int16) bool { return r >= REG_R0 && r <= REG_R15 }

func (e *encoder) globalAddress(a obj.Addr, dst uint16) {
	// FDPIC can place text and data at independent addresses. Load a
	// pointer from a writable pool so startup can relocate it.
	name := fmt.Sprintf("%s.c33addr.%s.%d.%t", e.ctxt.Pkgpath, a.Sym.Name, a.Sym.ABI(), a.Sym.Static())
	pool := e.ctxt.LookupInit(name, func(s *obj.LSym) {
		s.Set(obj.AttrLocal, true)
		flags := obj.NOPTR
		if a.Sym.Static() {
			s.Set(obj.AttrStatic, true)
		} else {
			// The Go compiler and assembler can each emit this address.
			flags |= obj.DUPOK
		}
		s.Type = objabi.SDATA
		s.WriteAddr(e.ctxt, 0, e.ctxt.Arch.PtrSize, a.Sym, 0)
		e.ctxt.Globl(s, int64(e.ctxt.Arch.PtrSize), flags)
	})
	e.sym.R = append(e.sym.R, obj.Reloc{Off: int32(len(e.code)), Siz: 2, Type: objabi.R_C33_DPREL, Sym: pool})
	e.emit(0xc000, 0xc000, 0x30f0|dst) // ld.w Rd, [%r15+doff(pool)]
	if a.Offset != 0 {
		e.immediate(0x6000, dst, uint32(a.Offset))
	}
}

func (e *encoder) address(a obj.Addr) (int16, int64) {
	switch a.Name {
	case obj.NAME_AUTO:
		return REGSP, e.frame + a.Offset
	case obj.NAME_PARAM:
		return REGSP, e.frame + 4 + a.Offset
	case obj.NAME_NONE:
		if a.Sym == nil {
			return a.Reg, a.Offset
		}
	}
	return 0, 0
}

type moveEncoding struct {
	size             int64
	reg, load, store uint16
	loadSP, storeSP  uint16
}

var moveEncodings = map[obj.As]moveEncoding{
	AMOVB:  {1, 0xa100, 0x2000, 0x3400, 0x4000, 0x5400},
	AMOVBU: {1, 0xa500, 0x2400, 0x3400, 0x4400, 0x5400},
	AMOVH:  {2, 0xa900, 0x2800, 0x3800, 0x4800, 0x5800},
	AMOVHU: {2, 0xad00, 0x2c00, 0x3800, 0x4c00, 0x5800},
	AMOVW:  {4, 0x2e00, 0x3000, 0x3c00, 0x5000, 0x5c00},
}

func (e *encoder) memory(p *obj.Prog, a obj.Addr, r int16, store bool, enc moveEncoding) {
	base, offset := e.address(a)
	if (!reg(base) && base != REGSP) || !reg(r) || offset < 0 || offset > 0x3ffffff || offset%enc.size != 0 {
		e.ctxt.Diag("%v: unsupported C33 memory address", p)
		return
	}
	dst := uint16(r - REG_R0)
	if base == REGSP {
		op := enc.loadSP
		if store {
			op = enc.storeSP
		}
		if offset/enc.size <= 63 {
			e.emit(op | uint16(offset/enc.size)<<4 | dst)
		} else {
			// Prefix words change SP offsets from access units to bytes.
			e.immediate(op, dst, uint32(offset))
		}
		return
	}
	op := enc.load
	if store {
		op = enc.store
	}
	if offset != 0 {
		e.emit(ext(uint32(offset)>>13), ext(uint32(offset)))
	}
	e.emit(op | uint16(base-REG_R0)<<4 | dst)
}

func (e *encoder) instruction(p *obj.Prog) {
	from, to := p.From, p.To
	switch p.As {
	case obj.ATEXT, obj.ANOP, obj.AFUNCDATA, obj.APCDATA:
		return
	case obj.ARET:
		if to.Type == obj.TYPE_NONE {
			e.emit(0x0640)
			return
		}
	case AMOVB, AMOVBU, AMOVH, AMOVHU, AMOVW:
		enc := moveEncodings[p.As]
		if p.As == AMOVW && from.Type == obj.TYPE_REG && to.Type == obj.TYPE_REG {
			if from.Reg == REGPSR && reg(to.Reg) {
				e.emit(0xa400 | uint16(to.Reg-REG_R0))
				return
			}
			if to.Reg == REGPSR && reg(from.Reg) {
				e.emit(0xa000 | uint16(from.Reg-REG_R0)<<4)
				return
			}
			if from.Reg == REGSP && reg(to.Reg) {
				e.emit(0xa410 | uint16(to.Reg-REG_R0))
				return
			}
			if to.Reg == REGSP && reg(from.Reg) {
				e.emit(0xa001 | uint16(from.Reg-REG_R0)<<4)
				return
			}
			if (from.Reg == REGALR || from.Reg == REGAHR) && reg(to.Reg) {
				e.emit(0xa420 | uint16(from.Reg-REGALR)<<4 | uint16(to.Reg-REG_R0))
				return
			}
			if (to.Reg == REGALR || to.Reg == REGAHR) && reg(from.Reg) {
				e.emit(0xa002 | uint16(to.Reg-REGALR) | uint16(from.Reg-REG_R0)<<4)
				return
			}
		}
		if to.Type == obj.TYPE_REG && reg(to.Reg) {
			dst := uint16(to.Reg - REG_R0)
			switch from.Type {
			case obj.TYPE_REG:
				if reg(from.Reg) {
					e.emit(enc.reg | uint16(from.Reg-REG_R0)<<4 | dst)
					return
				}
			case obj.TYPE_CONST:
				if p.As == AMOVW && from.Offset >= math.MinInt32 && from.Offset <= math.MaxUint32 {
					e.immediate(0x6c00, dst, uint32(from.Offset))
					return
				}
			case obj.TYPE_MEM:
				e.memory(p, from, to.Reg, false, enc)
				return
			case obj.TYPE_ADDR:
				if p.As == AMOVW && from.Sym != nil &&
					(from.Name == obj.NAME_EXTERN || from.Name == obj.NAME_STATIC) &&
					from.Offset >= math.MinInt32 && from.Offset <= math.MaxUint32 {
					e.globalAddress(from, dst)
					return
				}
				base, offset := e.address(from)
				if p.As != AMOVW || offset < math.MinInt32 || offset > math.MaxInt32 {
					break
				}
				if base == REGSP {
					e.emit(0xa410 | dst) // ld.w Rd, %sp
					e.immediate(0x6000, dst, uint32(offset))
					return
				}
				if reg(base) {
					e.emit(0x2e00 | uint16(base-REG_R0)<<4 | dst)
					e.immediate(0x6000, dst, uint32(offset))
					return
				}
			}
		}
		if from.Type == obj.TYPE_REG && to.Type == obj.TYPE_MEM {
			e.memory(p, to, from.Reg, true, enc)
			return
		}
	case AADD, ASUB:
		if to.Type == obj.TYPE_REG && to.Reg == REGSP && from.Type == obj.TYPE_CONST && from.Offset >= 0 && from.Offset <= math.MaxInt32 && from.Offset%4 == 0 {
			if from.Offset > 4092 {
				op := uint16(0x6000)
				if p.As == ASUB {
					op = 0x6400
				}
				e.emit(0xa41e) // ld.w %r14, %sp
				e.immediate(op, 14, uint32(from.Offset))
				e.emit(0xa0e1) // ld.w %sp, %r14
				return
			}
			op := uint16(0x8000)
			if p.As == ASUB {
				op = 0x8400
			}
			e.emit(op | uint16(from.Offset/4))
			return
		}
		if from.Type == obj.TYPE_CONST && from.Offset >= 0 && from.Offset <= math.MaxUint32 && to.Type == obj.TYPE_REG && reg(to.Reg) {
			op := uint16(0x6000)
			if p.As == ASUB {
				op = 0x6400
			}
			e.immediate(op, uint16(to.Reg-REG_R0), uint32(from.Offset))
			return
		}
		fallthrough
	case AAND, AOR, AXOR, ACMP, AADC, ASLL, ASRL, ASRA, ARL, AMLTUW, AMLTW:
		if to.Type == obj.TYPE_REG && reg(to.Reg) {
			dst := uint16(to.Reg - REG_R0)
			if from.Type == obj.TYPE_REG && reg(from.Reg) {
				op := map[obj.As]uint16{
					AADD: 0x2200, ASUB: 0x2600, AAND: 0x3200, AOR: 0x3600, AXOR: 0x3a00,
					ACMP: 0x2a00, AADC: 0xb800, ASLL: 0x8d00, ASRL: 0x8900, ASRA: 0x9100, ARL: 0x9d00,
					AMLTUW: 0xae00, AMLTW: 0xaa00,
				}[p.As]
				e.emit(op | uint16(from.Reg-REG_R0)<<4 | dst)
				return
			}
			if (p.As == ASLL || p.As == ASRL || p.As == ASRA || p.As == ARL) &&
				from.Type == obj.TYPE_CONST && from.Offset >= 0 && from.Offset < 32 {
				op := map[obj.As]uint16{ASLL: 0x8c00, ASRL: 0x8800, ASRA: 0x9000, ARL: 0x9c00}[p.As]
				if from.Offset >= 16 {
					op = map[obj.As]uint16{ASLL: 0x2700, ASRL: 0x2300, ASRA: 0x2b00, ARL: 0x3700}[p.As]
				}
				e.emit(op | uint16(from.Offset&15)<<4 | dst)
				return
			}
			if p.As == ACMP && from.Type == obj.TYPE_CONST && from.Offset >= -32 && from.Offset <= 31 {
				e.emit(0x6800 | uint16(from.Offset&63)<<4 | dst)
				return
			}
		}
	case ANOPHW:
		e.emit(0x0000)
		return
	case AINT:
		if from.Type == obj.TYPE_CONST && from.Offset >= 0 && from.Offset <= 3 {
			e.emit(0x0480 | uint16(from.Offset))
			return
		}
	case APSRCLR:
		if from.Type == obj.TYPE_CONST && from.Offset >= 0 && from.Offset <= 31 {
			e.emit(0xbf80 | uint16(from.Offset))
			return
		}
	}
	e.ctxt.Diag("%v: unsupported C33 instruction or operands", p)
}
