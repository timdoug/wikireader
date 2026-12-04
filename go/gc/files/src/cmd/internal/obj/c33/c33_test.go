// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

package c33

import (
	"cmd/internal/obj"
	"cmd/internal/objabi"
	"encoding/binary"
	"slices"
	"testing"
)

func TestAddressPoolPreservesInlineHashes(t *testing.T) {
	ctxt := obj.Linknew(&Linkc33)
	ctxt.Pkgpath = "testpkg"
	ctxt.DiagFunc = t.Fatalf
	e := encoder{ctxt: ctxt, sym: &obj.LSym{Name: "testpkg.load"}}
	targets := []*obj.LSym{
		ctxt.Lookup("testpkg.matcher#NNZf7pcKE6U=#"),
		ctxt.Lookup("testpkg.matcher#nDs80Pc7D+c=#"),
		ctxt.Lookup("testpkg.matcher%23NNZf7pcKE6U=%23"),
	}
	seen := make(map[string]bool)
	for i, target := range targets {
		e.globalAddress(obj.Addr{Sym: target}, 4)
		pool := e.sym.R[i].Sym
		name := obj.TrimInlineHash(pool.Name)
		if seen[name] {
			t.Errorf("object-file address pool name %q is shared by multiple targets", name)
		}
		seen[name] = true
		if len(pool.R) != 1 || pool.R[0].Sym != target {
			t.Errorf("address pool for %s has relocations %v", target.Name, pool.R)
		}
	}
}

func TestBranchSize(t *testing.T) {
	for _, test := range []struct{ delta, size int64 }{
		{-(1 << 21) - 2, 6}, {-(1 << 21), 4},
		{-258, 4}, {-256, 2}, {254, 2}, {256, 4},
		{(1 << 21) - 2, 4}, {1 << 21, 6},
	} {
		if got := branchSize(test.delta); got != test.size {
			t.Errorf("branchSize(%d) = %d, want %d", test.delta, got, test.size)
		}
	}
}

func TestCompactBranches(t *testing.T) {
	ctxt := obj.Linknew(&Linkc33)
	ctxt.DiagFunc = t.Fatalf
	sym := &obj.LSym{Name: "branches"}
	text := &obj.Prog{As: obj.ATEXT}
	sym.NewFuncInfo().Text = text
	last := text
	appendProg := func(as obj.As) *obj.Prog {
		last.Link = &obj.Prog{As: as}
		last = last.Link
		return last
	}
	setTarget := func(branch, target *obj.Prog) {
		branch.To.Type = obj.TYPE_BRANCH
		branch.To.SetTarget(target)
	}
	near := appendProg(ABEQ)
	label := appendProg(obj.APCDATA)
	call := appendProg(obj.ACALL)
	call.To = obj.Addr{Type: obj.TYPE_BRANCH, Sym: ctxt.Lookup("callee")}
	forward := appendProg(obj.AJMP)
	for range 128 {
		appendProg(ANOPHW)
	}
	end := appendProg(obj.ANOP)
	backward := appendProg(ABNE)
	local := appendProg(obj.AJMP)
	ret := appendProg(obj.ARET)
	setTarget(near, label)
	setTarget(forward, end)
	setTarget(backward, label)
	setTarget(local, end)

	assemble(ctxt, sym, nil)
	for _, test := range []struct {
		prog *obj.Prog
		pc   int64
	}{
		{near, 0}, {label, 2}, {call, 2}, {forward, 8},
		{end, 268}, {backward, 268}, {local, 272}, {ret, 274},
	} {
		if test.prog.Pc != test.pc {
			t.Errorf("%v PC = %d, want %d", test.prog.As, test.prog.Pc, test.pc)
		}
	}
	if len(sym.R) != 1 || sym.R[0].Off != 2 || sym.R[0].Type != objabi.R_C33_CALL {
		t.Errorf("relocations = %+v, want a call relocation at offset 2", sym.R)
	}
	want := []uint16{0x1801, 0xc000, 0xc000, 0x1c00, 0xc000, 0x1e81}
	want = append(want, make([]uint16, 128)...)
	want = append(want, 0xdfff, 0x1a7a, 0x1efe, 0x0640)
	var got []uint16
	for code := sym.P; len(code) >= 2; code = code[2:] {
		got = append(got, binary.LittleEndian.Uint16(code))
	}
	if !slices.Equal(got, want) {
		t.Errorf("instruction words = %#x, want %#x", got, want)
	}
}
