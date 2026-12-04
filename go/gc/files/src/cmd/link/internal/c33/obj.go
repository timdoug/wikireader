// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

// Package c33 implements ELF relocation output for the Epson C33.
package c33

import (
	"cmd/internal/objabi"
	"cmd/internal/sys"
	"cmd/link/internal/ld"
	"cmd/link/internal/loader"
)

const (
	rC33_32    = 1
	rC33_RH    = 6
	rC33_RM    = 7
	rC33_RL    = 8
	rC33_DH    = 12
	rC33_DL    = 13
	rC33_REL32 = 39
)

func Init() (*sys.Arch, ld.Arch) {
	return sys.ArchC33, ld.Arch{
		Funcalign:  2,
		Minalign:   4,
		Maxalign:   16,
		Dwarfregsp: 16,
		Dwarfreglr: 22, // Return PC saved on the stack.

		Adddynrel: func(*ld.Target, *loader.Loader, *ld.ArchSyms, loader.Sym, loader.Reloc, int) bool {
			return false
		},
		Archinit:  archinit,
		Archreloc: archreloc,
		Extreloc:  extreloc,
		Gentext:   func(*ld.Link, *loader.Loader) {},

		ELF: ld.ELFArch{
			Reloc1:    elfreloc1,
			RelocSize: ld.ELF32RELASIZE,
		},
	}
}

func archinit(ctxt *ld.Link) {
	if ctxt.HeadType != objabi.Hlinux {
		ld.Exitf("unsupported C33 target for -H: %v", ctxt.HeadType)
	}
	ld.Elfinit(ctxt)
	ld.HEADR = ld.ELFRESERVE
	if *ld.FlagRound == -1 {
		*ld.FlagRound = 4096
	}
	if *ld.FlagTextAddr == -1 {
		*ld.FlagTextAddr = int64(ld.HEADR)
	}
}

func archreloc(target *ld.Target, _ *loader.Loader, _ *ld.ArchSyms, r loader.Reloc, _ loader.Sym, word int64) (int64, int, bool) {
	if target.IsExternal() && r.Siz() == 2 {
		switch r.Type() {
		case objabi.R_C33_CALL, objabi.R_C33_JUMP:
			return word, 3, true
		case objabi.R_C33_DPREL:
			return word, 2, true
		}
	}
	return word, 0, false
}

func extreloc(target *ld.Target, ldr *loader.Loader, r loader.Reloc, s loader.Sym) (loader.ExtReloc, bool) {
	if target.IsExternal() && r.Siz() == 2 {
		switch r.Type() {
		case objabi.R_C33_CALL, objabi.R_C33_JUMP, objabi.R_C33_DPREL:
			return ld.ExtrelocViaOuterSym(ldr, r, s), true
		}
	}
	return loader.ExtReloc{}, false
}

func elfreloc1(ctxt *ld.Link, out *ld.OutBuf, _ *loader.Loader, _ loader.Sym, r loader.ExtReloc, _ int, sectoff int64) bool {
	return writeReloc(out, r, uint32(ld.ElfSymForReloc(ctxt, r.Xsym)), uint32(sectoff))
}

func writeReloc(out *ld.OutBuf, r loader.ExtReloc, sym, offset uint32) bool {
	write := func(kind, offset uint32) {
		out.Write32(offset)
		out.Write32(sym<<8 | kind)
		out.Write32(uint32(r.Xadd))
	}
	switch r.Type {
	case objabi.R_C33_CALL, objabi.R_C33_JUMP:
		if r.Size != 2 {
			return false
		}
		write(rC33_RH, offset)
		write(rC33_RM, offset+2)
		write(rC33_RL, offset+4)
	case objabi.R_C33_DPREL:
		if r.Size != 2 {
			return false
		}
		write(rC33_DH, offset)
		write(rC33_DL, offset+2)
	case objabi.R_ADDR, objabi.R_DWARFSECREF, objabi.R_PCREL:
		if r.Size != 4 {
			return false
		}
		kind := uint32(rC33_32)
		if r.Type == objabi.R_PCREL {
			kind = rC33_REL32
		}
		write(kind, offset)
	default:
		return false
	}
	return true
}
