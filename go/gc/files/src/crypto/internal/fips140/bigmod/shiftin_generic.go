// Copyright 2021 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build !c33 || purego

package bigmod

import "math/bits"

//go:norace
func shiftInBit(x, d, modulus []uint, mask, bit uint) (carry, borrow uint) {
	x = x[:len(modulus)]
	d = d[:len(modulus)]
	carry = bit
	for i := range modulus {
		l := x[i] ^ (mask & (x[i] ^ d[i]))
		x[i], carry = bits.Add(l, l, carry)
		d[i], borrow = bits.Sub(x[i], modulus[i], borrow)
	}
	return
}
