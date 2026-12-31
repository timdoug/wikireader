# Rust on the WikiReader

Rust applications for Grifo and WikiReader Linux can use LLVM or GCC, and
those for the MMU system (`kv260/`) use LLVM.
The GCC toolchain compiles through
[rustc_codegen_gcc](https://github.com/rust-lang/rustc_codegen_gcc) driving
the C33 GCC 16.2 backend through libgccjit. The LLVM toolchain uses rustc's
LLVM backend with the C33 target in `host-tools/toolchain-c33/llvm`.
`hello/` is a `no_std` Grifo application that prints on the serial port
and the panel, draws a Sierpinski triangle, and returns to the launcher
at the next tap. `abitest/` checks
the calling convention against the C compiler: 107 calls in both
directions with structs of every shape around the C33 register/stack rule,
narrow and 64-bit scalars, floats and variadic arguments.  C sources in a
crate's `c/` are compiled with the C applications' flags and linked in.

## Building with LLVM

Build the C33 LLVM tools on the host with
`host-tools/toolchain-c33/llvm/build.sh`. For Linux, build the LLVM world
in `wr-linux` with `linux/llvm-world.sh`. The Rust cross-build needs its
musl sysroot with libunwind. On macOS, copy that sysroot out of the VM
from the repository root:

```sh
sdk="$PWD/host-tools/toolchain-c33/work/llvm-sysroot"
mkdir -p "$sdk"
limactl shell wr-linux -- sh -c \
    'tar -C "$HOME/wr-linux/llvm/install/c33-linux-musl/sysroot" -cf - .' |
    tar -C "$sdk" -xf -
SYSROOT="$sdk" host-tools/toolchain-c33/llvm/runtimes.sh
```

The runtimes script installs the host clang's C33 compiler-rt builtins and
builds the Grifo stubs and mini-libc. `WR_RUST_LLVM_BIN` can select another
C33 LLVM bin directory and `WR_RUST_LLVM_SYSROOT` another musl sysroot.
`build-rustc-llvm.sh` runs at low priority with three jobs by default.

From `rust/`:

```sh
./fetch.sh
./build-rustc-llvm.sh
WR_RUST_BACKEND=llvm ./build.sh hello
WR_RUST_BACKEND=llvm ./build.sh abitest
python3 test.py --backend llvm

WR_RUST_BACKEND=llvm ./build-std.sh
for app in stdhello unwindtest sdprobe; do
    WR_RUST_BACKEND=llvm ./build-linux.sh "$app"
done
python3 test-linux.py --backend llvm
```

LLVM uses the `c33-llvm` toolchain under the same workspace rustup as
`c33`. Its targets are `c33-epson-none-llvm`,
`c33-unknown-linux-musl-llvm` and, for the MMU system,
`c33mmu-unknown-linux-musl`. Linux std selects
`system-llvm-libunwind` so Rust panics use the same FDPIC unwinder as
LLVM C++. The LLVM application files end in `-llvm.app` or `-llvm.bin`.
The test scripts put them on the virtual card under the usual launcher
and regression names. The Linux test uses `linux/artifacts/llvm` by default
with `--backend llvm`.

## Linux on the extended core

`c33mmu-unknown-linux-musl` is Linux with an MMU: position-independent ELF
executables and shared libraries, native TLS, hardware floating point and
`ll.w`/`sc.w` and `ll.d`/`sc.d` atomics. It uses the `c33-llvm` toolchain and the sysroot of
the `c33mmu-linux-musl` LLVM toolchain (`linux/llvm-toolchain.sh` with
`C33_LINUX_TARGET=c33mmu-linux-musl` and its own `WR_LLVM_WORK`):

```sh
sdk="$PWD/host-tools/toolchain-c33/work/llvm-sysroot-mmu"
mkdir -p "$sdk"
limactl shell wr-linux -- sh -c \
    'tar -C "$HOME/wr-linux/llvm-mmu/install/c33mmu-linux-musl/sysroot" -cf - .' |
    tar -C "$sdk" -xf -
SYSROOT="$sdk" C33_LINUX_TRIPLE=c33mmu-unknown-linux-musl \
    host-tools/toolchain-c33/llvm/runtimes.sh
```

and from `rust/`, after `build-rustc-llvm.sh`:

```sh
export WR_RUST_BACKEND=llvm-mmu
./build-std.sh
for app in stdhello unwindtest abitest; do ./build-linux.sh "$app"; done
mmutest/build.sh
./test-mmu.py           # the MMU kernel in wremu-kv260, four CPUs
./test-mmu.py --qemu    # qemu-c33 in the VM
```

Programs are static PIEs by default and run on an image without any
library. `RUSTFLAGS=-Ctarget-feature=-crt-static` links musl and
`libunwind.so.1` dynamically; the image then needs the latter from the
sysroot. Both FDPIC targets set `target_abi = "fdpic"`, which tells the
two systems apart in `cfg`.

`mmutest/` checks what this system adds: eight threads on atomics, locks
and a barrier, thread-local destructors, child processes and pipes, the
message for a stack overflow in a spawned thread, a symbolized panic
backtrace, TCP, and a Rust `cdylib` with thread-local storage loaded by
`dlopen`. Overflowing the stack of the main thread is a plain `SIGSEGV`,
which is the behavior of Rust with musl on every architecture.

## GCC pieces

- `gcc/patches/jit/`: libgccjit for the C33, applied after the port's own
  patches (`host-tools/toolchain-c33/gcc/patches`) in a tree of its own.
  0101 is GCC trunk's jit work since 16, 0102 the rust-lang GCC fork's
  changes that rustc_codegen_gcc needs, 0103 the build against macOS's
  libc++ and the Darwin export list, 0104 one EH personality however many
  declarations name it (the C33's gas has no .cfi directives, so a unit
  has a single personality).
- `patches/rust-0001` adds `Arch::C33` to rustc_target with the GCC port's
  C calling convention (see its `ABI.md`). A record with the scalar mode
  of a single `f32` or `f64` follows that type, including C33ext's FP
  registers. Other scalar records use integer registers. Records without
  a scalar mode return through a hidden pointer and travel by value on
  the stack. `rust-0003` adds the built-in Linux
  targets. `rust-0004` supports C33 object files for crate metadata.
- `patches/rustc_codegen_gcc-0001`: `-C llvm-args` reach the GCC driver as
  well as cc1, so `-mc33pe` reaches the assembler and the objects link with
  the C applications', and a target's own llvm-args are passed first.
  0002: a variadic call's anonymous arguments are passed as anonymous (on
  the C33 they are all on the stack).  0003: `target_has_reliable_f128_math`
  on glibc targets only, since musl has no `expf128` and the rest of the
  `*f128` functions GCC lowers `f128` math to.  0004: no
  `-Wstringop-overflow`: a dangling `Weak` is the address `usize::MAX`, and
  where `Weak::clone` is not inlined GCC warned of the atomic add to its
  count, at an address near zero, on a path that never runs.
- `c33-epson-none.json`: the target.  `build.sh` links as
  `samo-lib/grifo/Mk/application-pre.mk` does: `application.lds`, libgrifo,
  mini-libc and the `-mc33pe` libgcc.

A codegen backend is a rustc_private crate and has to be built against the
compiler that loads it, so rustc is built here: stage 2, as a nightly is,
with stage 1's rlibs as its rustc-dev, linked into rustup as `c33`.
Everything goes to `work/` (git-ignored, about 8 GB); nothing to `~/.rustup`
or `~/.cargo`.

## Building with GCC

    ./fetch.sh          # rustc_codegen_gcc, rustup + its nightly, rustc's source
    ./build-gccjit.sh   # work/install/lib/libgccjit.so (the toolchain's binutils first)
    JOBS=2 ./build-rustc.sh    # stage-2 rustc with Arch::C33, ~25 min at 4 jobs
    (cd work/rustc_codegen_gcc && RUSTUP_HOME=$PWD/../rustup CARGO_HOME=$PWD/../cargo \
        ../cargo/bin/cargo +c33 build --release)
    ./build.sh hello    # hello/hello.app
    ./build.sh abitest  # abitest/abitest.app
    ./test.py           # wremu: flash -> Grifo -> menu tap -> each app -> menu

Bootstrap has to run with the caller's environment: a different
`CARGO_HOME` changes every crate's fingerprint and rebuilds both stages.

## Linux: std with GCC

`stdhello/` is a program for C33 Linux with Rust's full standard library
(`c33-unknown-linux-musl`: musl, static FDPIC, no MMU): arguments,
the environment, files, threads over a channel and a clock.  It needs:

- `patches/libc-0001`: the C33 in the libc crate's musl module (riscv32's
  layout and syscall numbers, which C33 musl shares), fetched by
  `fetch.sh` at the version std's `Cargo.lock` names.
- `patches/rust-0002`: std's per-architecture lists, no stack-overflow
  guard page (no MMU), and libgcc's unwinder (`gcc_eh`), as the
  toolchain's C++ uses.
- The C33 Linux GCC on the Mac, built by the toolchain's own scripts
  against the VM's musl sysroot, and a libgccjit for it:

      D=../host-tools/toolchain-c33/work/install/c33-linux-musl; mkdir -p $D
      limactl shell wr-linux -- tar -C wr-linux/toolchain/install/c33-linux-musl \
          -cf - sysroot | tar -C $D -xf -
      (cd ../host-tools/toolchain-c33 && C33_TARGET=c33-linux-musl \
          C33_BINUTILS_CONFIGURE=--with-sysroot=$PWD/work/install/c33-linux-musl/sysroot \
          binutils/build.sh $PWD/work && C33_TARGET=c33-linux-musl gcc/rebuild.sh $PWD/work final)
      C33_TARGET=c33-linux-musl ./build-gccjit.sh
      ./build-std.sh      # the target's std, backend and libgccjit, in the toolchain
      ./build-linux.sh    # stdhello/stdhello.bin
      ./test-linux.py     # wremu: Grifo -> linux.app -> r

On the device the card carries `stdhello.bin`, `unwindtest.bin` (as
`unwind.bin`) and `sdprobe.bin` at the top and `card/bin/r` as `bin/r`:
`r` at the Linux shell runs them all, checks them and leaves the output
in `rust.txt` on the card.

`c33-unknown-linux-musl` is built into rustc (`patches/rust-0003`), and
`build-std.sh` installs it in the toolchain: the standard
library, built by rustc_codegen_gcc, in the toolchain's
`lib/rustlib/c33-unknown-linux-musl/lib`, the backend in its
`codegen-backends` and the libgccjit for the target beside it.  So

    cargo +c33 build --target c33-unknown-linux-musl

needs neither `-Zbuild-std` nor `-Zcodegen-backend`: the target names
`gcc` as its codegen backend.  libgccjit compiles in-process with only the
options it is given, so the target carries the Linux driver's defaults
(`-mcore=c33pe -mfdpic -msep-data`) as llvm-args, which the backend passes
on.  It links `-lgcc` last: GCC calls libgcc helpers such as `__ucmpdi2`
that Rust's compiler_builtins does not have.  `unwindtest/` and
`i128probe/` use the toolchain's std; `stdhello/` and `sdprobe/` build
their own with `-Zbuild-std`, leaving out the backtrace symbolizer and
panic unwinding that the toolchain's std includes (the symbolizer was
200 kB of stdhello's 450).

`unwindtest/` builds with `panic = "unwind"`, the target's default:
catch_unwind, destructors run on the way out, a panicking thread's join
and a second panic, through libgcc's DWARF unwinder as C++ exceptions are.
A program that sets `panic = "abort"` (stdhello) leaves the unwinder and
its tables out.

## The test suites of core and alloc

`libtests/` builds library/coretests and library/alloctests from the rust
checkout and runs them: under C33 Linux in wremu through Grifo, one program
a boot, or for the MMU system with qemu-c33 in the VM.

    libtests/build.sh       # the programs, listed in target/TARGET/tests.txt
    libtests/run.py

    WR_RUST_BACKEND=llvm-mmu libtests/build.sh
    libtests/run.py --mmu   # about 15 seconds

core has a test program for each file or directory of its suite. alloc is
one crate, built in three parts. On the MMU system all 4,541 tests pass.

The no-MMU system sets these limits:
- The alloc suite is more code than one segment can hold (the kernel
  allocates at most 4 MB contiguous), so `split.py` writes three parts:
  tests/lib.rs with a third of the modules, plus any module the others use.
- A part has over 2 MB of text, past the reach of a short call: the programs
  build with `-mlong-calls` and link musl and libgcc dynamically
  (`-Ctarget-feature=-crt-static`), so the precompiled C is reached
  through the PLT.
- Each test runs on its own thread, and the default 2 MB stack is real
  memory here: `RUST_MIN_STACK=262144`.
- Each part is a package of its own (`alloc-1` to `alloc-3`), so its test
  crate keeps the name `alloctests`, which some tests check.
- The sort tests take a short list of lengths (patches/rust-0002).

## f128

Rust's `f128` is GCC's `_Float128`: IEEE quad precision in software,
libgcc's soft-fp routines (`__addtf3`, `__lttf2`, ...), on bare metal and
Linux alike.  A quad is passed by reference and returned in memory
(`host-tools/toolchain-c33/gcc/ABI.md`, "Quad precision").
compiler_builtins has the arithmetic too; the math functions (`exp`,
`ln`, `powf`, ...) are the C library's `*f128`, which musl does not have,
so `cfg(target_has_reliable_f128_math)` is off on C33 Linux (core's tests
of them are left out) and a program that calls them does not link.

## On the device

Use the card's usual short names for either backend, such as `hello.app`
for `hello-llvm.app` and `unwind.bin` for `unwindtest-llvm.bin`.

Convert the icon and copy both files to the card, and add a line to
`init.ini`:

    samo-lib/grifo/scripts/xpm2icon --icon=hello.ico hello/hello.xpm

    hello.ico : hello.app
