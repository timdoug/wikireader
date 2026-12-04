// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build linux && c33

package runtime

import (
	"internal/abi"
	"internal/goarch"
	"unsafe"
)

type sigctxt struct {
	info *siginfo
	ctxt unsafe.Pointer
}

//go:nosplit
//go:nowritebarrierrec
func (c *sigctxt) regs() *sigcontext { return &(*ucontext)(c.ctxt).uc_mcontext }

//go:nosplit
//go:nowritebarrierrec
func (c *sigctxt) sigpc() uintptr { return uintptr(c.regs().pc) }

func (c *sigctxt) sigsp() uintptr       { return uintptr(c.regs().sp) }
func (c *sigctxt) siglr() uintptr       { return 0 }
func (c *sigctxt) fault() uintptr       { return uintptr(c.info.si_addr) }
func (c *sigctxt) sigaddr() uint32      { return c.info.si_addr }
func (c *sigctxt) sigcode() uint32      { return uint32(c.info.si_code) }
func (c *sigctxt) set_sigaddr(x uint32) { c.info.si_addr = x }
func (c *sigctxt) set_sigcode(x uint32) { c.info.si_code = int32(x) }

func dumpregs(c *sigctxt) {
	regs := c.regs()
	for i, r := range regs.r {
		print("r", i, " ", hex(r), "\n")
	}
	print("alr ", hex(regs.alr), "\n")
	print("ahr ", hex(regs.ahr), "\n")
	print("sp  ", hex(regs.sp), "\n")
	print("pc  ", hex(regs.pc), "\n")
	print("psr ", hex(regs.psr), "\n")
}

func (c *sigctxt) preparePanic(_ uint32, gp *g) {
	pc, sp := c.sigpc(), c.sigsp()
	target := abi.FuncPCABIInternal(sigpanic)
	if shouldPushSigpanic(gp, pc, *(*uintptr)(unsafe.Pointer(sp))) {
		c.pushCall(target, pc)
	} else {
		c.regs().pc = uint32(target)
	}
}

func (c *sigctxt) pushCall(targetPC, resumePC uintptr) {
	regs := c.regs()
	sp := uintptr(regs.sp) - goarch.PtrSize
	*(*uintptr)(unsafe.Pointer(sp)) = resumePC
	regs.sp = uint32(sp)
	regs.pc = uint32(targetPC)
}
