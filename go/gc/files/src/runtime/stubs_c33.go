//go:build c33

package runtime

// C33 stack unwinding uses the stack pointer and pcdata.
//
//go:nosplit
func getfp() uintptr { return 0 }
