// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

package main

func init() {
	// R0–R3 are preserved by the C ABI. Keep this initial Go ABI0 code
	// in the caller-save registers so a C ABI bridge need only move arguments.
	regs := []string{"R4", "R5", "R6", "R7", "R8", "R9", "SP", "SB", "R11", "g"}
	var gp regMask
	for i := range 6 {
		gp = gp.addReg(uint(i))
	}
	sp := regMaskAt(6)
	sb := regMaskAt(7)
	ctxt := regMaskAt(8)
	g := regMaskAt(9)
	pointers := gp.union(sp).union(g)
	callerSave := gp.union(ctxt)
	values := regInfo{outputs: []regMask{gp}}
	unary := regInfo{inputs: []regMask{gp}, outputs: []regMask{gp}}
	binary := regInfo{inputs: []regMask{gp, gp}, outputs: []regMask{gp}}
	load := regInfo{inputs: []regMask{pointers}, outputs: []regMask{gp}}
	address := regInfo{inputs: []regMask{pointers.union(sb)}, outputs: []regMask{gp}}
	store := regInfo{inputs: []regMask{pointers, gp}}
	ops := []opData{
		{name: "MOVWconst", reg: values, asm: "MOVW", aux: "Int32", rematerializeable: true},
		{name: "MOVWaddr", argLength: 1, reg: address, asm: "MOVW", aux: "SymOff", symEffect: "Addr", rematerializeable: true},
		{name: "MOVWload", argLength: 2, reg: load, asm: "MOVW", aux: "SymOff", symEffect: "Read"},
		{name: "MOVWstore", argLength: 3, reg: store, asm: "MOVW", aux: "SymOff", symEffect: "Write"},
		{name: "MOVBstore", argLength: 3, reg: store, asm: "MOVB", aux: "SymOff", symEffect: "Write"},
		{name: "MOVHstore", argLength: 3, reg: store, asm: "MOVH", aux: "SymOff", symEffect: "Write"},
		{name: "ZeroMem", argLength: 2, reg: regInfo{inputs: []regMask{pointers}}, aux: "TypSize"},
		{name: "MoveMem", argLength: 3, reg: regInfo{inputs: []regMask{pointers, pointers}, clobbers: ctxt}, aux: "TypSize"},
		{name: "ADD", argLength: 2, reg: binary, asm: "ADD", resultInArg0: true, commutative: true},
		{name: "SUB", argLength: 2, reg: binary, asm: "SUB", resultInArg0: true},
		{name: "AND", argLength: 2, reg: binary, asm: "AND", resultInArg0: true, commutative: true},
		{name: "OR", argLength: 2, reg: binary, asm: "OR", resultInArg0: true, commutative: true},
		{name: "XOR", argLength: 2, reg: binary, asm: "XOR", resultInArg0: true, commutative: true},
		{name: "MUL", argLength: 2, reg: binary, asm: "MLTUW", commutative: true},
		{name: "HMUL", argLength: 2, reg: binary, asm: "MLTW", commutative: true},
		{name: "HMULU", argLength: 2, reg: binary, asm: "MLTUW", commutative: true},
		{name: "MULU", argLength: 2, reg: regInfo{inputs: []regMask{gp, gp}, outputs: []regMask{gp, gp}}, asm: "MLTUW", commutative: true},
		{name: "DIVU", argLength: 2, reg: binary},
		{name: "MODU", argLength: 2, reg: binary},
		{name: "CALLstatic", argLength: 1, reg: regInfo{clobbers: callerSave}, aux: "CallOff", call: true},
		{name: "CALLclosure", argLength: 3, reg: regInfo{inputs: []regMask{gp, ctxt, {}}, clobbers: callerSave}, aux: "CallOff", call: true},
		{name: "CALLinter", argLength: 2, reg: regInfo{inputs: []regMask{gp}, clobbers: callerSave}, aux: "CallOff", call: true},
		{name: "CALLtail", argLength: 1, reg: regInfo{clobbers: callerSave}, aux: "CallOff", call: true, tailCall: true},
		{name: "CALLtailinter", argLength: 2, reg: regInfo{inputs: []regMask{gp}, clobbers: callerSave}, aux: "CallOff", call: true, tailCall: true},
		{name: "LoweredGetClosurePtr", reg: regInfo{outputs: []regMask{ctxt}}, zeroWidth: true},
		{name: "CallerPC", reg: values},
		{name: "CallerSP", argLength: 1, reg: values},
		{name: "LoweredNilCheck", argLength: 2, reg: regInfo{inputs: []regMask{pointers}}, nilCheck: true, faultOnNilArg0: true, clobberFlags: true},
		{name: "LoweredWB", argLength: 1, reg: regInfo{outputs: []regMask{regMaskAt(5)}}, clobberFlags: true, aux: "Int64"},
	}
	for _, asm := range []string{"MOVB", "MOVBU", "MOVH", "MOVHU"} {
		ops = append(ops,
			opData{name: asm + "reg", argLength: 1, reg: unary, asm: asm},
			opData{name: asm + "load", argLength: 2, reg: load, asm: asm, aux: "SymOff", symEffect: "Read"},
		)
	}
	for _, cc := range []string{"EQ", "NE", "LT", "LE", "LTU", "LEU"} {
		ops = append(ops, opData{name: "Set" + cc, argLength: 2, reg: binary, asm: "B" + cc})
	}
	for _, asm := range []string{"SLL", "SRL", "SRA", "RL"} {
		ops = append(ops,
			opData{name: asm, argLength: 2, reg: binary, asm: asm, resultInArg0: true},
			opData{name: asm + "const", argLength: 1, reg: unary, asm: asm, aux: "Int32", resultInArg0: true},
		)
	}
	blocks := []blockData{
		{name: "NZ", controls: 1},
		{name: "EQ", controls: 2},
		{name: "NE", controls: 2},
		{name: "LT", controls: 2},
		{name: "LE", controls: 2},
		{name: "LTU", controls: 2},
		{name: "LEU", controls: 2},
	}
	archs = append(archs, arch{
		name: "C33", pkg: "cmd/internal/obj/c33", genfile: "../../c33/ssa.go",
		ops: ops, blocks: blocks, regnames: regs, gpregmask: gp, specialregmask: ctxt,
		framepointerreg: -1, linkreg: -1,
	})
}
