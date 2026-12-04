// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

package c33

import (
	"cmd/compile/internal/base"
	"cmd/compile/internal/ir"
	"cmd/compile/internal/objw"
	"cmd/compile/internal/ssa"
	"cmd/compile/internal/ssagen"
	"cmd/compile/internal/types"
	"cmd/internal/obj"
	"cmd/internal/obj/c33"
)

func Init(arch *ssagen.ArchInfo) {
	arch.LinkArch = &c33.Linkc33
	arch.REGSP = c33.REGSP
	arch.MAXWIDTH = 1<<31 - 1
	arch.SoftFloat = true
	arch.ZeroRange = zeroRange
	arch.Ginsnop = func(pp *objw.Progs) *obj.Prog { return pp.Prog(c33.ANOPHW) }
	arch.SSAMarkMoves = func(*ssagen.State, *ssa.Block) {}
	arch.SSAGenValue = ssaGenValue
	arch.SSAGenBlock = ssaGenBlock
}

func zeroRange(pp *objw.Progs, p *obj.Prog, offset, count int64, zeroed *uint32) *obj.Prog {
	if count == 0 {
		return p
	}
	if *zeroed == 0 {
		p = pp.Append(p, c33.AMOVW, obj.TYPE_CONST, 0, 0, obj.TYPE_REG, c33.REG_R4, 0)
		*zeroed = 1
	}
	for n := int64(0); n < count; n += 4 {
		p = pp.Append(p, c33.AMOVW, obj.TYPE_REG, c33.REG_R4, 0, obj.TYPE_MEM, c33.REGSP, offset+n)
	}
	return p
}

func reg(r int16) obj.Addr { return obj.Addr{Type: obj.TYPE_REG, Reg: r} }

func moveFor(t *types.Type) obj.As {
	switch t.Size() {
	case 1:
		if t.IsSigned() {
			return c33.AMOVB
		}
		return c33.AMOVBU
	case 2:
		if t.IsSigned() {
			return c33.AMOVH
		}
		return c33.AMOVHU
	case 4:
		return c33.AMOVW
	}
	base.Fatalf("C33 cannot move %v", t)
	return obj.AXXX
}

func ssaGenValue(s *ssagen.State, v *ssa.Value) {
	switch v.Op {
	case ssa.OpCopy:
		if v.Type.IsMemory() || v.Reg() == v.Args[0].Reg() {
			return
		}
		p := s.Prog(c33.AMOVW)
		p.From, p.To = reg(v.Args[0].Reg()), reg(v.Reg())
	case ssa.OpLoadReg:
		p := s.Prog(moveFor(v.Type))
		ssagen.AddrAuto(&p.From, v.Args[0])
		p.To = reg(v.Reg())
	case ssa.OpStoreReg:
		p := s.Prog(moveFor(v.Type))
		p.From = reg(v.Args[0].Reg())
		ssagen.AddrAuto(&p.To, v)
	case ssa.OpC33MOVWconst:
		p := s.Prog(c33.AMOVW)
		p.From.SetConst(v.AuxInt)
		p.To = reg(v.Reg())
	case ssa.OpC33MOVWaddr:
		p := s.Prog(c33.AMOVW)
		p.From = obj.Addr{Type: obj.TYPE_ADDR, Reg: v.Args[0].Reg()}
		ssagen.AddAux(&p.From, v)
		p.To = reg(v.Reg())
	case ssa.OpC33MOVBload, ssa.OpC33MOVBUload, ssa.OpC33MOVHload, ssa.OpC33MOVHUload, ssa.OpC33MOVWload:
		p := s.Prog(v.Op.Asm())
		p.From = obj.Addr{Type: obj.TYPE_MEM, Reg: v.Args[0].Reg()}
		ssagen.AddAux(&p.From, v)
		p.To = reg(v.Reg())
	case ssa.OpC33MOVBstore, ssa.OpC33MOVHstore, ssa.OpC33MOVWstore:
		p := s.Prog(v.Op.Asm())
		p.From = reg(v.Args[1].Reg())
		p.To = obj.Addr{Type: obj.TYPE_MEM, Reg: v.Args[0].Reg()}
		ssagen.AddAux(&p.To, v)
	case ssa.OpC33MOVBreg, ssa.OpC33MOVBUreg, ssa.OpC33MOVHreg, ssa.OpC33MOVHUreg:
		p := s.Prog(v.Op.Asm())
		p.From, p.To = reg(v.Args[0].Reg()), reg(v.Reg())
	case ssa.OpC33ZeroMem:
		zeroMem(s, v)
	case ssa.OpC33MoveMem:
		moveMem(s, v)
	case ssa.OpC33ADD, ssa.OpC33SUB, ssa.OpC33AND, ssa.OpC33OR, ssa.OpC33XOR:
		p := s.Prog(v.Op.Asm())
		p.From, p.To = reg(v.Args[1].Reg()), reg(v.Reg())
	case ssa.OpC33MUL, ssa.OpC33HMUL, ssa.OpC33HMULU, ssa.OpC33MULU:
		mul := s.Prog(v.Op.Asm())
		mul.From, mul.To = reg(v.Args[1].Reg()), reg(v.Args[0].Reg())
		switch v.Op {
		case ssa.OpC33MUL:
			lo := s.Prog(c33.AMOVW)
			lo.From, lo.To = reg(c33.REGALR), reg(v.Reg())
		case ssa.OpC33HMUL, ssa.OpC33HMULU:
			hi := s.Prog(c33.AMOVW)
			hi.From, hi.To = reg(c33.REGAHR), reg(v.Reg())
		case ssa.OpC33MULU:
			hi := s.Prog(c33.AMOVW)
			hi.From, hi.To = reg(c33.REGAHR), reg(v.Reg0())
			lo := s.Prog(c33.AMOVW)
			lo.From, lo.To = reg(c33.REGALR), reg(v.Reg1())
		}
	case ssa.OpC33DIVU, ssa.OpC33MODU:
		divide(s, v)
	case ssa.OpC33SLLconst, ssa.OpC33SRLconst, ssa.OpC33SRAconst, ssa.OpC33RLconst:
		p := s.Prog(v.Op.Asm())
		p.From.SetConst(v.AuxInt)
		p.To = reg(v.Reg())
	case ssa.OpC33SLL, ssa.OpC33SRL, ssa.OpC33SRA:
		shift(s, v)
	case ssa.OpC33RL:
		p := s.Prog(c33.ARL)
		p.From, p.To = reg(v.Args[1].Reg()), reg(v.Reg())
	case ssa.OpC33SetLTU:
		// CMP sets the borrow flag when the unsigned left operand is
		// smaller. Read it as a word with ADC, keeping the carry chains
		// used by multiword arithmetic branch-free.
		cmp := s.Prog(c33.ACMP)
		cmp.From, cmp.To = reg(v.Args[1].Reg()), reg(v.Args[0].Reg())
		zero := s.Prog(c33.AMOVW)
		zero.From.SetConst(0)
		zero.To = reg(v.Reg())
		adc := s.Prog(c33.AADC)
		adc.From, adc.To = zero.To, zero.To
	case ssa.OpC33SetEQ, ssa.OpC33SetNE, ssa.OpC33SetLT, ssa.OpC33SetLE, ssa.OpC33SetLEU:
		cmp := s.Prog(c33.ACMP)
		cmp.From, cmp.To = reg(v.Args[1].Reg()), reg(v.Args[0].Reg())
		set := s.Prog(c33.AMOVW)
		set.From.SetConst(1)
		set.To = reg(v.Reg())
		skip := s.Prog(v.Op.Asm())
		clear := s.Prog(c33.AMOVW)
		clear.From.SetConst(0)
		clear.To = set.To
		skip.To.Type = obj.TYPE_BRANCH
		skip.To.SetTarget(s.Prog(obj.ANOP))
	case ssa.OpC33CALLstatic, ssa.OpC33CALLclosure, ssa.OpC33CALLinter:
		s.Call(v)
	case ssa.OpC33CALLtail, ssa.OpC33CALLtailinter:
		s.TailCall(v)
	case ssa.OpC33LoweredGetClosurePtr:
		ssagen.CheckLoweredGetClosurePtr(v)
	case ssa.OpC33LoweredWB:
		p := s.Prog(obj.ACALL)
		p.To = obj.Addr{Type: obj.TYPE_MEM, Name: obj.NAME_EXTERN, Sym: ir.Syms.GCWriteBarrier[v.AuxInt-1]}
	case ssa.OpC33CallerPC:
		p := s.Prog(c33.AMOVW)
		p.From = obj.Addr{Type: obj.TYPE_MEM, Name: obj.NAME_PARAM, Offset: -4}
		p.To = reg(v.Reg())
	case ssa.OpC33CallerSP:
		p := s.Prog(c33.AMOVW)
		p.From = obj.Addr{Type: obj.TYPE_ADDR, Name: obj.NAME_PARAM}
		p.To = reg(v.Reg())
	case ssa.OpC33LoweredNilCheck:
		cmp := s.Prog(c33.ACMP)
		cmp.From.SetConst(0)
		cmp.To = reg(v.Args[0].Reg())
		nonnull := s.Prog(c33.ABNE)
		trap := s.Prog(c33.AINT)
		trap.From.SetConst(1) // The kernel reports this trap as SIGSEGV.
		setTarget(nonnull, s.Prog(obj.ANOP))
	default:
		v.Fatalf("C33 SSA value is unavailable: %s", v.LongString())
	}
}

func setTarget(p, target *obj.Prog) {
	p.To.Type = obj.TYPE_BRANCH
	p.To.SetTarget(target)
}

func memWidth(t *types.Type) (int64, obj.As) {
	// Copy or clear pointer fields in one store.
	width := min(int64(4), t.Alignment())
	switch width {
	case 1:
		return 1, c33.AMOVB
	case 2:
		return 2, c33.AMOVH
	}
	return 4, c33.AMOVW
}

func zeroMem(s *ssagen.State, v *ssa.Value) {
	width, move := memWidth(v.Aux.(*types.Type))
	zero := s.Prog(c33.AMOVW)
	zero.From.SetConst(0)
	zero.To = reg(c33.REG_R14)
	if v.AuxInt <= 16 {
		for offset := int64(0); offset < v.AuxInt; offset += width {
			store := s.Prog(move)
			store.From = zero.To
			store.To = obj.Addr{Type: obj.TYPE_MEM, Reg: v.Args[0].Reg(), Offset: offset}
		}
		return
	}
	ptr := s.Prog(c33.AMOVW)
	ptr.From, ptr.To = reg(v.Args[0].Reg()), reg(c33.REG_R12)
	count := s.Prog(c33.AMOVW)
	count.From.SetConst(v.AuxInt / width)
	count.To = reg(c33.REG_R10)
	store := s.Prog(move)
	store.From = zero.To
	store.To = obj.Addr{Type: obj.TYPE_MEM, Reg: ptr.To.Reg}
	step := s.Prog(c33.AADD)
	step.From.SetConst(width)
	step.To = ptr.To
	decrement := s.Prog(c33.ASUB)
	decrement.From.SetConst(1)
	decrement.To = count.To
	setTarget(s.Prog(c33.ABNE), store)
}

func moveMem(s *ssagen.State, v *ssa.Value) {
	width, move := memWidth(v.Aux.(*types.Type))
	dst, src, count := reg(c33.REG_R12), reg(c33.REG_R14), reg(c33.REG_R10)
	p := s.Prog(c33.AMOVW)
	p.From, p.To = reg(v.Args[0].Reg()), dst
	p = s.Prog(c33.AMOVW)
	p.From, p.To = reg(v.Args[1].Reg()), src
	p = s.Prog(c33.AMOVW)
	p.From.SetConst(v.AuxInt / width)
	p.To = count
	p = s.Prog(c33.ACMP)
	p.From, p.To = src, dst
	forward := s.Prog(c33.ABLEU)

	adjust := func(op obj.As, ptr obj.Addr, amount int64) *obj.Prog {
		p := s.Prog(op)
		p.From.SetConst(amount)
		p.To = ptr
		return p
	}
	loop := func(step obj.As) *obj.Prog {
		load := s.Prog(move)
		load.From = obj.Addr{Type: obj.TYPE_MEM, Reg: src.Reg}
		load.To = reg(c33.REG_R11)
		store := s.Prog(move)
		store.From = load.To
		store.To = obj.Addr{Type: obj.TYPE_MEM, Reg: dst.Reg}
		adjust(step, src, width)
		adjust(step, dst, width)
		adjust(c33.ASUB, count, 1)
		setTarget(s.Prog(c33.ABNE), load)
		return load
	}

	// Copy backwards when the destination might overlap a later part of src.
	adjust(c33.AADD, src, v.AuxInt-width)
	adjust(c33.AADD, dst, v.AuxInt-width)
	loop(c33.ASUB)
	done := s.Prog(obj.AJMP)
	setTarget(forward, loop(c33.AADD))
	setTarget(done, s.Prog(obj.ANOP))
}

func shift(s *ssagen.State, v *ssa.Value) {
	// The hardware uses the low five bits of a variable shift count.
	// For larger counts Go produces zero or the arithmetic sign mask.
	count, dst := reg(v.Args[1].Reg()), reg(v.Reg())
	cmp := s.Prog(c33.ACMP)
	cmp.From.SetConst(31)
	cmp.To = count
	inRange := s.Prog(c33.ABLEU)
	if v.Op == ssa.OpC33SRA {
		sign := s.Prog(c33.ASRA)
		sign.From.SetConst(31)
		sign.To = dst
	} else {
		zero := s.Prog(c33.AMOVW)
		zero.From.SetConst(0)
		zero.To = dst
	}
	done := s.Prog(obj.AJMP)
	p := s.Prog(v.Op.Asm())
	p.From, p.To = count, dst
	setTarget(inRange, p)
	setTarget(done, s.Prog(obj.ANOP))
}

func divide(s *ssagen.State, v *ssa.Value) {
	result := reg(v.Reg())
	divisor, rem, count := reg(c33.REG_R12), reg(c33.REG_R14), reg(c33.REG_R10)
	emit := func(as obj.As, from, to obj.Addr) *obj.Prog {
		p := s.Prog(as)
		p.From, p.To = from, to
		return p
	}
	constant := func(n int64) obj.Addr {
		return obj.Addr{Type: obj.TYPE_CONST, Offset: n}
	}

	emit(c33.AMOVW, reg(v.Args[1].Reg()), divisor)
	emit(c33.AMOVW, reg(v.Args[0].Reg()), result)
	emit(c33.AMOVW, constant(0), rem)
	emit(c33.AMOVW, constant(32), count)
	// Shift each dividend bit into the remainder. As each quotient bit
	// is determined, write it back into the vacated bit of result.
	loop := emit(c33.AADD, result, result)
	emit(c33.AADC, rem, rem)
	overflow := s.Prog(c33.ABLTU) // C is set when the remainder overflowed.
	emit(c33.ACMP, divisor, rem)
	smaller := s.Prog(c33.ABLTU)
	setTarget(overflow, emit(c33.ASUB, divisor, rem))
	emit(c33.AADD, constant(1), result)
	setTarget(smaller, emit(c33.ASUB, constant(1), count))
	setTarget(s.Prog(c33.ABNE), loop)
	if v.Op == ssa.OpC33MODU {
		emit(c33.AMOVW, rem, result)
	}
}

var branches = map[ssa.BlockKind]obj.As{
	ssa.BlockC33NZ: c33.ABNE, ssa.BlockC33EQ: c33.ABEQ, ssa.BlockC33NE: c33.ABNE,
	ssa.BlockC33LT: c33.ABLT, ssa.BlockC33LE: c33.ABLE, ssa.BlockC33LTU: c33.ABLTU, ssa.BlockC33LEU: c33.ABLEU,
}

func ssaGenBlock(s *ssagen.State, b, next *ssa.Block) {
	switch b.Kind {
	case ssa.BlockPlain, ssa.BlockDefer:
		if b.Succs[0].Block() != next {
			s.Br(obj.AJMP, b.Succs[0].Block())
		}
	case ssa.BlockRet:
		s.Prog(obj.ARET)
	case ssa.BlockExit, ssa.BlockRetJmp:
	default:
		jump, ok := branches[b.Kind]
		if !ok {
			b.Fatalf("C33 SSA block is unavailable: %s", b.LongString())
		}
		p := s.Prog(c33.ACMP)
		p.To = reg(b.Controls[0].Reg())
		if b.Kind == ssa.BlockC33NZ {
			p.From.SetConst(0)
		} else {
			p.From = reg(b.Controls[1].Reg())
		}
		s.Br(jump, b.Succs[0].Block())
		if b.Succs[1].Block() != next {
			s.Br(obj.AJMP, b.Succs[1].Block())
		}
	}
}
