# Go 1.27.4 on C33

This port of the standard Go distribution recognizes `linux/c33` and builds
native FDPIC Linux executables. The `gc` backend uses Go's stack ABI0, and
`cmd/link` hands C33 ELF32 RELA objects to the existing LLVM linker.
The link separates read-only data from code to reduce the size of each
segment the no-MMU loader must allocate contiguously. The runtime reserves
physically backed regions for the heap.

Build with a Go 1.27.4 installation and the repository's C33 LLVM and
musl SDK. Use a kernel built from the current Linux overlay so it can
recognize a Go stack in an anonymous mapping below the exec stack. The
build defaults to three jobs and keeps its toolchain and cache under
`go/work/gc`.

```sh
go/gc/build.sh
go/gc/test.sh
```

Build a program from the repository root with the patched Go command and
the host C33 clang driver. `CC` selects the driver for the FDPIC link.

```sh
sdk=$PWD/go/work/gc/toolchain
llvm=$PWD/host-tools/toolchain-c33/work
export GOROOT="$sdk" GOTOOLCHAIN=local GOMAXPROCS=3
export GOCACHE="$PWD/go/work/gc/cache"
export GOOS=linux GOARCH=c33 CGO_ENABLED=0
export CC="\"$llvm/llvm-build/bin/clang\" --target=c33-unknown-linux-musl \"--sysroot=$llvm/llvm-sysroot\" -static"
"$sdk/bin/go" build -p=3 -o go/work/gc/hello.bin go/hello/main.go
"$sdk/bin/go" build -p=3 std
```

The test builds a package with `GOOS=linux GOARCH=c33 go build` and
assembles the C33 syscall and atomic primitives. A temporary bridge
hands their code to the C33 LLVM toolchain, producing
`go/work/gc/smoke/probe.bin`. Grifo boots the LLVM-built Linux image
and runs that executable. The test covers Go-to-Go calls, narrow
arguments, integer arithmetic, block copies, relocated globals,
syscall results and errno, memory mapping, the monotonic clock, and
atomics on 8-, 32-, and 64-bit values. The harness checks the
stack-guard branch and the atomic checks for nil and misaligned
pointers with distinct exit codes.

The same test boots three executables built by `go build` using the C33
runtime. One grows the stack recursively, builds a map of slices through
goroutines and channels, and checks it after garbage collection. The
existing `go/hello` program checks `fmt`, elapsed time, and a file round
trip. The standard-library workload checks SHA-256, reflection with large
arguments, nil-panic recovery, time64 file metadata, subprocesses, and HTTP
over a Unix socket. The WikiReader kernel enables Unix-domain networking.

`go/gc/gen-syscall.sh` refreshes the checked-in Linux syscall declarations
from the C33 LLVM musl sysroot. It boots the Linux image under Grifo to
capture musl's errno and signal strings. The supported configuration uses
`CGO_ENABLED=0`. FIPS 140-3 mode requires a 32 MiB entropy scratch buffer,
so the port supports the default Go cryptography mode on the WikiReader.

The SDK builds applications on the host. On a WikiReader with 32 MiB of
SDRAM, a large executable can fail to load when a segment exceeds the
largest available contiguous allocation. Under Grifo, the C33 assembler
started and reported its version, while the C33 Go driver and linker hit
that allocation limit. The stripped Go compiler alone requires more than
32 MiB of mapped segments.
