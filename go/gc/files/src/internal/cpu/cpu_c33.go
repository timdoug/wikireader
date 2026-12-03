//go:build c33

package cpu

// Keep Go's 64-byte spacing for padded runtime records on the cacheless
// S1C33E07.
const CacheLinePadSize = 64

func doinit() {}
