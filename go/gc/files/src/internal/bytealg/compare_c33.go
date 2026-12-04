// Copyright 2018 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

//go:build c33

package bytealg

import "unsafe"

func Compare(a, b []byte) int {
	return compare(unsafe.Pointer(unsafe.SliceData(a)), unsafe.Pointer(unsafe.SliceData(b)), len(a), len(b))
}

func CompareString(a, b string) int {
	return runtime_cmpstring(a, b)
}

// runtime.cmpstring calls are emitted by the compiler. Keep this signature
// for packages that link to it. See go.dev/issue/67401.
//
//go:linkname runtime_cmpstring runtime.cmpstring
func runtime_cmpstring(a, b string) int {
	return compare(unsafe.Pointer(unsafe.StringData(a)), unsafe.Pointer(unsafe.StringData(b)), len(a), len(b))
}

func compare(a, b unsafe.Pointer, lenA, lenB int) int {
	difference := comparePrefix(a, b, min(lenA, lenB))
	if difference == 0 {
		difference = lenA - lenB
	}
	if difference < 0 {
		return -1
	}
	if difference > 0 {
		return 1
	}
	return 0
}

func comparePrefix(a, b unsafe.Pointer, n int) int {
	if a == b {
		return 0
	}

	i := 0
	if (uintptr(a)^uintptr(b))&3 == 0 {
		for ; i < n && (uintptr(a)+uintptr(i))&3 != 0; i++ {
			x, y := *(*byte)(unsafe.Add(a, i)), *(*byte)(unsafe.Add(b, i))
			if x != y {
				return int(x) - int(y)
			}
		}
		for ; i <= n-4; i += 4 {
			x, y := *(*uint32)(unsafe.Add(a, i)), *(*uint32)(unsafe.Add(b, i))
			if x != y {
				// Examine only the differing word in address order.
				n = i + 4
				break
			}
		}
	}
	for ; i < n; i++ {
		x, y := *(*byte)(unsafe.Add(a, i)), *(*byte)(unsafe.Add(b, i))
		if x != y {
			return int(x) - int(y)
		}
	}
	return 0
}
