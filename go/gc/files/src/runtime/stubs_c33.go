// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33

package runtime

// C33 stack unwinding uses the stack pointer and pcdata.
//
//go:nosplit
func getfp() uintptr { return 0 }
