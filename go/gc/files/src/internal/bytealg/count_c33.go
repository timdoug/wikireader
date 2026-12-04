// Copyright 2018 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build c33

package bytealg

import "unsafe"

func Count(b []byte, c byte) int {
	return countByte(unsafe.Pointer(unsafe.SliceData(b)), len(b), c)
}

func CountString(s string, c byte) int {
	return countByte(unsafe.Pointer(unsafe.StringData(s)), len(s), c)
}

func countByte(p unsafe.Pointer, n int, c byte) int {
	i, count := 0, 0
	for ; i < n && (uintptr(p)+uintptr(i))&3 != 0; i++ {
		if *(*byte)(unsafe.Add(p, i)) == c {
			count++
		}
	}

	const lowBits, lowSevenBits = 0x01010101, 0x7f7f7f7f
	target := uint32(c) * lowBits
	for ; i <= n-4; i += 4 {
		x := *(*uint32)(unsafe.Add(p, i)) ^ target
		// Addition sets the high bit for nonzero low bits in each byte
		// without carrying into the next byte.
		x |= (x & lowSevenBits) + lowSevenBits
		matches := (^x >> 7) & lowBits
		count += int(matches * lowBits >> 24)
	}
	for ; i < n; i++ {
		if *(*byte)(unsafe.Add(p, i)) == c {
			count++
		}
	}
	return count
}
