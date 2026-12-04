// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

// c33export connects the smoke test's Go code to the C33 ELF assembler
// while cmd/link and the target runtime are being brought up.
package main

import (
	"bufio"
	"cmd/internal/archive"
	"cmd/internal/goobj"
	"cmd/internal/objabi"
	"fmt"
	"io"
	"log"
	"os"
	"regexp"
)

func definitionCount(r *goobj.Reader) uint32 {
	return uint32(r.NSym() + r.NHashed64def() + r.NHasheddef() + r.NNonpkgdef())
}

func find(path, name string) (*goobj.Reader, uint32, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, 0, err
	}
	defer f.Close()
	a, err := archive.Parse(f, false)
	if err != nil {
		return nil, 0, err
	}
	for _, entry := range a.Entries {
		if entry.Type != archive.EntryGoObj || entry.Obj.Arch != "c33" {
			continue
		}
		data := make([]byte, entry.Obj.Size)
		if _, err := f.ReadAt(data, entry.Obj.Offset); err != nil {
			return nil, 0, err
		}
		r := goobj.NewReaderFromBytes(data, false)
		if r == nil {
			return nil, 0, fmt.Errorf("invalid Go object %s", entry.Name)
		}
		for index := range definitionCount(r) {
			sym := r.Sym(index)
			if sym.Name(r) == name && objabi.SymKind(sym.Type()).IsText() {
				return r, index, nil
			}
		}
	}
	return nil, 0, fmt.Errorf("C33 text symbol %s is missing", name)
}

func localSymbol(r *goobj.Reader, edge goobj.SymRef) (uint32, bool) {
	switch edge.PkgIdx {
	case goobj.PkgIdxSelf:
		return edge.SymIdx, edge.SymIdx < uint32(r.NSym())
	case goobj.PkgIdxNone:
		index := uint32(r.NSym()+r.NHashed64def()+r.NHasheddef()) + edge.SymIdx
		return index, edge.SymIdx < uint32(r.NNonpkgdef())
	default:
		return 0, false
	}
}

func emitBytes(out io.Writer, code []byte) {
	for start := 0; start < len(code); start += 16 {
		for i, b := range code[start:min(start+16, len(code))] {
			if i == 0 {
				fmt.Fprint(out, "\t.byte ")
			} else {
				fmt.Fprint(out, ", ")
			}
			fmt.Fprintf(out, "0x%02x", b)
		}
		fmt.Fprintln(out)
	}
}

func emit(out io.Writer, r *goobj.Reader, entry uint32, name string) error {
	labels := map[uint32]string{entry: name}
	queue := []uint32{entry}
	fmt.Fprintf(out, ".globl %s\n", name)
	for at := 0; at < len(queue); at++ {
		index := queue[at]
		label := labels[index]
		sym := r.Sym(index)
		kind := objabi.SymKind(sym.Type())
		if kind.IsText() {
			fmt.Fprintf(out, ".text\n.p2align 1\n.type %[1]s,@function\n%[1]s:\n", label)
		} else if kind == objabi.SDATA || kind == objabi.SNOPTRDATA {
			fmt.Fprintf(out, ".data\n.p2align 2\n.type %[1]s,@object\n%[1]s:\n", label)
		} else {
			return fmt.Errorf("%s has a section that requires a C33 Go linker", sym.Name(r))
		}
		code := r.Data(index)
		emitted := 0
		for _, reloc := range r.Relocs(index) {
			offset := int(reloc.Off())
			target, local := localSymbol(r, reloc.Sym())
			if !local || reloc.Add() != 0 || offset < emitted || offset > len(code) {
				return fmt.Errorf("%s has a relocation that requires a C33 Go linker", sym.Name(r))
			}
			if labels[target] == "" {
				labels[target] = fmt.Sprintf(".Lgo_c33_%d", target)
				queue = append(queue, target)
			}
			emitBytes(out, code[emitted:offset])
			switch objabi.RelocType(reloc.Type()) {
			case objabi.R_C33_CALL, objabi.R_C33_JUMP:
				if !kind.IsText() || reloc.Siz() != 2 ||
					!objabi.SymKind(r.Sym(target).Type()).IsText() {
					return fmt.Errorf("%s has an invalid C33 control-flow relocation", sym.Name(r))
				}
				op := "xcall"
				if objabi.RelocType(reloc.Type()) == objabi.R_C33_JUMP {
					op = "xjp"
				}
				fmt.Fprintf(out, "\t%s %s\n", op, labels[target])
				emitted = offset + 6
			case objabi.R_C33_DPREL:
				if !kind.IsText() || reloc.Siz() != 2 {
					return fmt.Errorf("%s has an invalid C33 data-pointer relocation", sym.Name(r))
				}
				fmt.Fprintf(out, "\text doff_hi(%[1]s)\n\text doff_lo(%[1]s)\n", labels[target])
				emitted = offset + 4
			case objabi.R_ADDR:
				if kind.IsText() || reloc.Siz() != 4 {
					return fmt.Errorf("%s has an invalid C33 address relocation", sym.Name(r))
				}
				fmt.Fprintf(out, "\t.long %s\n", labels[target])
				emitted = offset + 4
			default:
				return fmt.Errorf("%s has a relocation that requires a C33 Go linker", sym.Name(r))
			}
			if emitted > len(code) {
				return fmt.Errorf("%s has a relocation outside the symbol", sym.Name(r))
			}
		}
		emitBytes(out, code[emitted:])
		fmt.Fprintf(out, ".size %[1]s, .-%[1]s\n", label)
	}
	fmt.Fprintln(out, ".section .note.GNU-stack,\"\",@progbits")
	return nil
}

func main() {
	log.SetFlags(0)
	if len(os.Args) != 4 {
		log.Fatal("usage: c33export FILE.o GO_SYMBOL ELF_SYMBOL")
	}
	name := os.Args[3]
	if !regexp.MustCompile(`^[A-Za-z_][A-Za-z0-9_]*$`).MatchString(name) {
		log.Fatalf("invalid ELF symbol %q", name)
	}
	r, index, err := find(os.Args[1], os.Args[2])
	if err != nil {
		log.Fatal(err)
	}
	out := bufio.NewWriter(os.Stdout)
	if err := emit(out, r, index, name); err != nil {
		log.Fatal(err)
	}
	if err := out.Flush(); err != nil {
		log.Fatal(err)
	}
}
