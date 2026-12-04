// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

package linux

// C33 Linux uses the 32-bit asm-generic syscall table.
const (
	SYS_CLOSE         = 57
	SYS_FCNTL         = 25 // fcntl64
	SYS_MPROTECT      = 226
	SYS_PRCTL         = 167
	SYS_EPOLL_CTL     = 21
	SYS_EPOLL_PWAIT   = 22
	SYS_EPOLL_CREATE1 = 20
	SYS_EPOLL_PWAIT2  = 441
	SYS_EVENTFD2      = 19
	SYS_OPENAT        = 56
	SYS_PREAD64       = 67
	SYS_READ          = 63
	SYS_UNAME         = 160

	EFD_NONBLOCK = 0x800
	O_LARGEFILE  = 0x8000
)

type EpollEvent struct {
	Events uint32
	Data   [8]byte
}
