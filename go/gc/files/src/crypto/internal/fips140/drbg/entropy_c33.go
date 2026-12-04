// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33

package drbg

func getEntropy() *[SeedSize]byte {
	panic("FIPS 140-3 entropy generation is not supported on C33")
}
