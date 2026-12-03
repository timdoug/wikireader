# Go on the WikiReader

The standard Go 1.27.4 toolchain targets `linux/c33`. It builds the pure-Go
standard library and statically linked FDPIC executables. The Grifo tests
exercise the Go runtime, file I/O, reflection, subprocesses, and Unix
sockets. [Build and test Go 1.27.4 for C33](gc/README.md)

## GCC Go

The C33 Linux port uses GCC 16.2's Go frontend and `libgo`. The compiler
runs in the `wr-linux` build VM and emits C33 FDPIC ELF for musl. `libgo`
reports `linux/c33` and its standard library comes from Go 1.18.

From the repository root, with the VM's C33 Linux GCC and musl toolchain
already built by `linux/toolchain.sh` and `linux/musl/build.sh`:

```sh
limactl shell wr-linux -- "$PWD/go/build.sh"
limactl shell wr-linux -- "$PWD/go/build-app.sh"
python3 go/test.py
```

The build uses three jobs by default. `go/build.sh compiler` builds only
the cross-compiler. `go/build-app.sh` takes an optional directory
containing a Go main package and writes a statically linked binary to
`go/work/`. The default is `go/work/hello.bin`, loaded by the emulator as
`gohello.bin` on the card. The smoke test boots Linux through Grifo and
checks the target name, goroutines and channels, a garbage collection,
and a file round trip.

C33 goroutine switching preserves the callee-saved registers and the
FDPIC module data pointer. On no-MMU Linux, anonymous mappings have
physical backing from the start. The heap grows in smaller, page-aligned
regions and reuses freed pages within those mappings. Goroutines use fixed
256 KiB stacks on the C33.

This build has libffi disabled, so the reflection features that use it
are unavailable. The build scripts target host-side cross-compilation.
