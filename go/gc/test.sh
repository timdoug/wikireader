#!/bin/sh
# Compile and assemble Go 1.27 code, then run it through Grifo on C33 Linux.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
work=$here/../work/gc
sdk=$work/toolchain
out=$work/smoke
llvm_work=$root/host-tools/toolchain-c33/work
llvm_bin=${WR_GO_LLVM_BIN:-$llvm_work/llvm-build/bin}
sysroot=${WR_GO_LLVM_SYSROOT:-$llvm_work/llvm-sysroot}
triple=c33-unknown-linux-musl
jobs=${JOBS:-3}

mkdir -p "$out"
export GOROOT="$sdk" GOTOOLCHAIN=local GOCACHE="$work/cache" GOWORK=off
export GOMAXPROCS="$jobs"
GOOS=$("$sdk/bin/go" env GOHOSTOS) GOARCH=$("$sdk/bin/go" env GOHOSTARCH) \
	"$sdk/bin/go" test -p "$jobs" cmd/internal/obj/c33 cmd/link/internal/c33
export GOOS=linux GOARCH=c33 CGO_ENABLED=0
export CC="\"$llvm_bin/clang\" --target=$triple \"--sysroot=$sysroot\" -static"
"$sdk/bin/go" build -p "$jobs" -o "$out/runtime.bin" "$here/smoke/runtime/main.go"
"$sdk/bin/go" build -p "$jobs" -o "$out/hello.bin" "$root/go/hello/main.go"
"$sdk/bin/go" build -p "$jobs" -o "$out/stdlib.bin" "$here/smoke/stdlib/main.go"
"$sdk/bin/go" build -p "$jobs" -buildmode=archive -o "$out/probe.a" "$here/smoke/probe.go"
"$sdk/bin/go" tool asm -p probe -I "$sdk/pkg/include" \
	-o "$out/asm.o" "$here/smoke/probe.s"
"$sdk/bin/go" tool asm -p probe -I "$sdk/pkg/include" \
	-o "$out/stack.o" "$here/smoke/stack.s"
"$sdk/bin/go" tool asm -p runtime -I "$sdk/pkg/include" \
	-o "$out/sys.o" "$sdk/src/runtime/sys_linux_c33.s"
syscall_pkg=internal/runtime/syscall/linux
"$sdk/bin/go" tool asm -p "$syscall_pkg" -I "$sdk/pkg/include" \
	-o "$out/syscall.o" "$sdk/src/$syscall_pkg/asm_linux_c33.s"
atomic_pkg=internal/runtime/atomic
"$sdk/bin/go" tool asm -p "$atomic_pkg" -I "$sdk/pkg/include" \
	-o "$out/atomic.o" "$sdk/src/$atomic_pkg/atomic_c33.s" "$here/smoke/atomic.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.Step go_step > "$out/go-step.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.Narrow go_narrow > "$out/go-narrow.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.Global go_global > "$out/go-global.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.Arithmetic go_arithmetic > "$out/go-arithmetic.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.CopyBlock go_copyblock > "$out/go-copyblock.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.Divide go_divide > "$out/go-divide.s"
"$work/bin/c33export" "$out/probe.a" command-line-arguments.LoadPointer go_load_pointer > "$out/go-load-pointer.s"
"$work/bin/c33export" "$out/asm.o" probe.TailIncrement go_asm > "$out/go-asm.s"
"$work/bin/c33export" "$out/stack.o" probe.StackProbe go_stack_probe > "$out/go-stack.s"
"$work/bin/c33export" "$out/sys.o" runtime.write1 go_write > "$out/go-write.s"
"$work/bin/c33export" "$out/sys.o" runtime.nanotime1 go_nanotime > "$out/go-nanotime.s"
"$work/bin/c33export" "$out/sys.o" runtime.mmap go_mmap > "$out/go-mmap.s"
"$work/bin/c33export" "$out/syscall.o" "$syscall_pkg.Syscall6" go_syscall > "$out/go-syscall.s"
"$work/bin/c33export" "$out/atomic.o" "$atomic_pkg.Cas" go_cas > "$out/go-cas.s"
"$work/bin/c33export" "$out/atomic.o" "$atomic_pkg.Xchg8" go_xchg8 > "$out/go-xchg8.s"
"$work/bin/c33export" "$out/atomic.o" "$atomic_pkg.Xadd64" go_xadd64 > "$out/go-xadd64.s"
"$llvm_bin/clang" --target="$triple" --sysroot="$sysroot" -static -O2 -Wl,--strip-all \
	"$here/smoke/main.c" "$here/smoke/bridge.s" "$out/go-step.s" "$out/go-asm.s" \
	"$out/go-write.s" "$out/go-syscall.s" "$out/go-narrow.s" \
	"$out/go-cas.s" "$out/go-xchg8.s" "$out/go-xadd64.s" "$out/go-global.s" \
	"$out/go-stack.s" "$out/go-arithmetic.s" "$out/go-nanotime.s" "$out/go-copyblock.s" \
	"$out/go-divide.s" "$out/go-mmap.s" "$out/go-load-pointer.s" -o "$out/probe.bin"
"$llvm_bin/llvm-readelf" -h "$out/probe.bin" | grep -E 'Machine:|Flags:'

images=$root/linux/artifacts/llvm
python3 "$root/linux/ask-app.py" --kernel "$images/linux.app" --rootfs "$images/linux.img" \
	--file "gcprobe.bin=$out/probe.bin" --file "gcrun.bin=$out/runtime.bin" \
	--file "gchello.bin=$out/hello.bin" --file "gcstd.bin=$out/stdlib.bin" --output "$out/ask" \
	'sleep 1; /mnt/sd/gcprobe.bin; echo gc_rc=$?; for mode in unaligned nil stack nilfault; do /mnt/sd/gcprobe.bin "$mode"; echo gc_${mode}_rc=$?; done; /mnt/sd/gcrun.bin; echo gc_runtime_rc=$?; /mnt/sd/gchello.bin; echo gc_hello_rc=$?; /mnt/sd/gcstd.bin; echo gc_stdlib_rc=$?' > "$out/transcript"
if ! grep -oF 'gc: Go 1.27 code, syscalls and atomics passed on C33' "$out/transcript" ||
   ! grep -q 'gc_rc=0$' "$out/transcript" ||
   ! grep -q 'gc_unaligned_rc=91$' "$out/transcript" ||
   ! grep -q 'gc_nil_rc=92$' "$out/transcript" ||
   ! grep -q 'gc_stack_rc=94$' "$out/transcript" ||
   ! grep -q 'gc_nilfault_rc=95$' "$out/transcript" ||
   ! grep -oF 'gc runtime: stack growth, goroutines, channels, maps and GC passed' "$out/transcript" ||
   ! grep -q 'gc_runtime_rc=0$' "$out/transcript" ||
   ! grep -oF 'go: goroutines, GC and file round trip passed' "$out/transcript" ||
   ! grep -q 'gc_hello_rc=0$' "$out/transcript" ||
   ! grep -oF 'gc stdlib: HTTP over a Unix socket passed' "$out/transcript" ||
   ! grep -q 'gc_stdlib_rc=0$' "$out/transcript"; then
	cat "$out/transcript" >&2
	exit 1
fi
