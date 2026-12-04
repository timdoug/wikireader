// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build c33

package goarch

const (
	_ArchFamily          = C33
	_DefaultPhysPageSize = 4096
	_PCQuantum           = 2
	_MinFrameSize        = 0
	_StackAlign          = 4
)
