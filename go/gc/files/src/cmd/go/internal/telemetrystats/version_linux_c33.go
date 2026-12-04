// Copyright notices and redistribution terms are in the LICENSE file
// at the root of the Go source tree.

//go:build !cmd_go_bootstrap && linux && c33

package telemetrystats

import (
	"cmd/internal/telemetry/counter"
	"fmt"
	"internal/syscall/unix"
)

func incrementVersionCounters() {
	major, minor := unix.KernelVersion()
	if major == 0 {
		counter.Inc("go/platform/host/linux/version:unknown-bad-format")
		return
	}
	counter.Inc(fmt.Sprintf("go/platform/host/linux/major-version:%d", major))
	counter.Inc(fmt.Sprintf("go/platform/host/linux/version:%d-%d", major, minor))
}
