// Copyright 2018 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build c33

package bytealg

import "unsafe"

func IndexByte(b []byte, c byte) int {
	return indexByte(unsafe.Pointer(unsafe.SliceData(b)), len(b), c)
}

func IndexByteString(s string, c byte) int {
	return indexByte(unsafe.Pointer(unsafe.StringData(s)), len(s), c)
}

func indexByte(p unsafe.Pointer, n int, c byte) int {
	i := 0
	// Read the leading bytes until the address is word-aligned.
	for ; i < n && (uintptr(p)+uintptr(i))&3 != 0; i++ {
		if *(*byte)(unsafe.Add(p, i)) == c {
			return i
		}
	}

	const lowBits, highBits = 0x01010101, 0x80808080
	target := uint32(c) * lowBits
	for ; i <= n-4; i += 4 {
		x := *(*uint32)(unsafe.Add(p, i)) ^ target
		// Matching bytes become zero. If any match, check this word
		// byte by byte to find the first one.
		if (x-lowBits)&^x&highBits != 0 {
			n = i + 4
			break
		}
	}
	for ; i < n; i++ {
		if *(*byte)(unsafe.Add(p, i)) == c {
			return i
		}
	}
	return -1
}
