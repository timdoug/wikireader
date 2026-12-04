// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

package c33

import (
	"cmd/internal/objabi"
	"cmd/internal/sys"
	"cmd/link/internal/ld"
	"cmd/link/internal/loader"
	"encoding/binary"
	"slices"
	"testing"
)

func TestELFRelocations(t *testing.T) {
	out := ld.NewOutBuf(sys.ArchC33)
	if !writeReloc(out, loader.ExtReloc{Type: objabi.R_C33_CALL, Size: 2, Xadd: 4}, 1, 6) {
		t.Fatal("failed to encode a C33 call relocation")
	}
	if !writeReloc(out, loader.ExtReloc{Type: objabi.R_ADDR, Size: 4}, 1, 12) {
		t.Fatal("failed to encode a C33 pointer relocation")
	}
	if !writeReloc(out, loader.ExtReloc{Type: objabi.R_C33_DPREL, Size: 2}, 1, 16) {
		t.Fatal("failed to encode a C33 data-pointer relocation")
	}
	// Compare with llvm-mc's ELF32 RELA output for xcall foo+4
	// at offset 6 followed by .long foo and a load relative to __dp.
	want := []uint32{
		6, 0x106, 4,
		8, 0x107, 4,
		10, 0x108, 4,
		12, 0x101, 0,
		16, 0x10c, 0,
		18, 0x10d, 0,
	}
	var got []uint32
	for data := out.Data(); len(data) >= 4; data = data[4:] {
		got = append(got, binary.LittleEndian.Uint32(data))
	}
	if !slices.Equal(got, want) {
		t.Errorf("ELF32 RELA words = %#x, want %#x", got, want)
	}
}
