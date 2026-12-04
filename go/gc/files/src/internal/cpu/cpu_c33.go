// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33

package cpu

// Keep Go's 64-byte spacing for padded runtime records on the cacheless
// S1C33E07.
const CacheLinePadSize = 64

func doinit() {}
