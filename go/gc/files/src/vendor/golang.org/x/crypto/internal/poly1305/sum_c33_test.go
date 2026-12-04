//go:build c33 && gc && !purego

package poly1305

import (
	"encoding/hex"
	"slices"
	"testing"
)

// RFC 8439 Appendix A.3 includes these carry and reduction cases.
func TestC33Poly1305RFC8439(t *testing.T) {
	mustHex := func(text string) []byte {
		t.Helper()
		b, err := hex.DecodeString(text)
		if err != nil {
			t.Fatal(err)
		}
		return b
	}
	type vector struct {
		number    int
		key       [32]byte
		data, tag string
	}
	case7 := [32]byte{0: 1}
	case9 := [32]byte{0: 2}
	case10 := [32]byte{0: 1, 8: 4}
	prefix := "e33594d7505e43b90000000000000000" + "3394d7505e4379cd0100000000000000" + "00000000000000000000000000000000"
	for _, v := range []vector{
		{7, case7, "ffffffffffffffffffffffffffffffff" + "f0ffffffffffffffffffffffffffffff" + "11000000000000000000000000000000", "05000000000000000000000000000000"},
		{8, case7, "ffffffffffffffffffffffffffffffff" + "fbfefefefefefefefefefefefefefefe" + "01010101010101010101010101010101", "00000000000000000000000000000000"},
		{9, case9, "fdffffffffffffffffffffffffffffff", "faffffffffffffffffffffffffffffff"},
		{10, case10, prefix + "01000000000000000000000000000000", "14000000000000005500000000000000"},
		{11, case10, prefix, "13000000000000000000000000000000"},
	} {
		var tag [TagSize]byte
		Sum(&tag, mustHex(v.data), &v.key)
		if want := mustHex(v.tag); !slices.Equal(tag[:], want) {
			t.Errorf("RFC 8439 vector %d: got %x, want %x", v.number, tag, want)
		}
	}
}
