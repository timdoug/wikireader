// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33 && !purego

package bigmod

// shiftInBit computes 2*x+bit and its trial subtraction in x and d.
// The slices have equal lengths. The mask selects x (0) or d (^uint(0))
// as input, and bit is either zero or one.
//
//go:noescape
func shiftInBit(x, d, modulus []uint, mask, bit uint) (carry, borrow uint)
