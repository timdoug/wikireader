# LLVM for the C33

An LLVM 23.1.8 back end for the Seiko Epson S1C33 PE core and the extended
core (`kv260/MMU.md`), with clang, the integrated assembler, lld and
compiler-rt's builtins. On Linux the toolchain also builds C++ with libc++,
libc++abi and libunwind. Its objects link with those of GCC, under the C33
ABI in `../gcc/ABI.md`. The triple selects the core and the ABI.

| Triple | Core | Output |
|---|---|---|
| `c33-unknown-elf` | PE | bare-metal Grifo applications |
| `c33-unknown-linux-musl` | PE | FDPIC programs and libraries |
| `c33mmu-unknown-elf` | extended | absolute-address code for the MMU kernel and bare metal |
| `c33mmu-unknown-linux-musl` | extended | ELF: PIE, static PIE, `ET_EXEC`, shared libraries |

    build.sh        the tarball, files/ and patches/ into work/llvm-src,
                    built into work/llvm-build (clang, lld, llc, llvm-mc,
                    llvm-objdump, llvm-ar and the other binary tools)
    runtimes.sh     compiler-rt's builtins (with its c33/ 32-bit division),
                    built by compiler-rt's own CMake into clang's resource
                    directory, and libgrifo (samo-lib/grifo/stubs) and
                    mini-libc into work/llvm-runtimes; with a Linux sysroot,
                    compiler-rt's builtins, crtbegin, crtend and
                    libclang_rt.atomic.so for c33-unknown-linux-musl too.
                    C33_LINUX_TRIPLE=c33mmu-unknown-linux-musl builds the
                    extended Linux runtimes and the absolute-address
                    builtins for the MMU kernel
    cxx-runtimes.sh libc++, libc++abi and libunwind for C33 Linux, built
                    together and installed in the musl sysroot, for the
                    same C33_LINUX_TRIPLE
    files/          the new files: llvm/lib/Target/C33, its ELF relocation
                    list, clang's target and ABI, lld's ELF/Arch/C33.cpp
    patches/        port/ registers the target in LLVM, clang, lld and
                    compiler-rt, whose crtbegin port/0006 also fixes for
                    FDPIC;
                    fixes/0007 and 0008 keep SimplifyCFG and CodeGenPrepare
                    from turning branches into selects the core lacks;
                    fixes/0009 keeps SelectionDAG from reading a split
                    vector argument out of the first stack slot;
                    fixes/0004 adds "OVERLAY ... > ivram AT> sdram" to
                    lld's script parser (samo-lib/grifo/lds/application.lds)
                    fixes/0010 keeps a variable that another ThinLTO
                    module addresses as data out of .rodata
                    fixes/0011 keeps merged copies within legal integer
                    widths when the kernel disables implicit SIMD
    update-port.py  writes a development tree's changes back into files/
                    and patches/
    tests/          check-encodings.py, scalar.py, torture.py, torture-mmu.py,
                    libc-test.py, vector.py

`build.sh` leaves a top-level `.git` in `work/llvm-src` alone, so the tree
can be a git checkout of the pristine tarball (`git init`, add, commit after
the first `build.sh`); `update-port.py` diffs it against that commit.

## The back end

The scalar instructions in `C33InstrInfo.td` use 16-bit words. The
extended core gives each register operand of its scalar arithmetic and
line transfers four bits. For example, `fadd.s %s4,%s12` fits in one
word. An `ext` prefix on that opcode space selects SIMD instead
(`C33InstrVector.td`). `tests/check-encodings.py` compares all 65,536
words on each core with GNU objdump. Wider immediates, symbol addresses and long displacements are
code generator pseudos, which `C33AsmPrinter.cpp` expands into one or two
`ext` words and the base instruction, in the shortest form for the
operands.  The printed assembly is EPSON gas syntax, relocation operators
included (`sym@h`, `sym@m`, `sym@l`, `sym@rh`, `doff_hi(sym)`), and the
assembler parser reads gas's `x` pseudos (`xld.w`, `xadd`, ...).

Branches, jumps and calls are relaxed by the assembler: `jrgt` reaches 256
bytes, `sjrgt` (one `ext`) 2 MB, `xjrgt` (two) anywhere; a call to another
section or file becomes `xcall` with an `R_C33_RH`/`RM`/`RL` triple.  lld
applies the relocations with the arithmetic of binutils' `bfd/elf32-c33.c`,
which never relaxes at link time either.

Code is generated for bare-metal Grifo applications (`-medda32` in GCC's
terms: absolute addresses through `ext` words).  Variadic calls follow GCC:
the last named argument is on the stack with the anonymous ones.  Atomics of
eight bytes or less are inline, with interrupts masked around the access (see
`gcc/ABI.md`); 64-bit addition and subtraction carry through `adc`/`sbc`; a
pre-emission pass fills delay slots (`call.d`, `jrcc.d`, `ret.d`).  The C
types and predefined macros are GCC's, `int32_t` as `long` included.
`-mno-long-calls`, GCC's option of that name, gives calls and jumps to
other sections one `ext` word, reaching 4 MB; the default is two.

What the code is made of follows the core.  Loops step pointers with the
`[%rb]+` loads and stores (post-increment addressing, which the cost model
gives loop strength reduction as its addressing mode); a `cmp %rX,0` whose register an ALU operation
has just set, for an eq/ne branch, is dropped; a select is a compare and a
branch, so the IR cost model makes it expensive, CodeGenPrepare turns
selects back into shared branches, and the two generic fixes keep small ifs
and `a || b` conditions as branches; and an innermost loop of 13 to 26
bytes starts a 16-byte line, so that it runs from the fetch queue
(the C33's loop fetch window).  compiler-rt's 32-bit division is the
assembly of `c33/udivsi3.S`: the alignment in five tests and a loop over
the quotient bits, the algorithm of libgcc's C33 routine.

A product of two words is one `mltu.w` or `mlt.w` with both halves read from
`%alr` and `%ahr`. For the extended core, clang has `__int128`, aligned to four
bytes, and compiler-rt has the functions for it. `runtimes.sh` also builds
`libclang_rt.profile.a` for that target, so `-fprofile-generate` works there.

## Linux on the PE core

For `c33-unknown-linux-musl` the code is FDPIC (`../gcc/ABI.md`): %r15
holds the module's data pointer, `__dp`; the module's own writable data is
`[%r15]` plus its offset in two `ext` words (`doff_hi`/`doff_lo`); every
other address, and every function's descriptor, is a pool word in `.data`;
calls through pointers load the callee's entry and %r15 from its
descriptor; %r15 is restored after each call.  A pool word holds a symbol
alone, and an offset is added in code, since the start code relocates only
values that lie in a segment.  Thread-local variables use GCC's sequences:
the thread pointer is the word at 0x1fbc, local and initial exec add a
`tlsle`/`tlsie` pool word to it, and the dynamic models call
`__tls_get_addr` with a `{tlsmod, tlsoff}` pool pair.

lld links FDPIC executables, static and dynamic, and shared libraries
(`-m c33fdpic`), in the formats of binutils' `bfd/elf32-c33.c`, which
musl's ld.so reads: a text and a data segment; `__dp` at the start of the
data segment, where a dynamic module's `.got.plt` starts with ld.so's two
words and `DT_PLTGOT` points; `.rofixup` listing every word holding an
address of an executable, with `__dp`'s address last; `R_C33_RELATIVE`
for a shared library's own addresses and `R_C33_FUNCDESC_VALUE` for its
functions' descriptors; descriptors of a module's own functions in `.got`;
a 28-byte `.plt` entry with a lazy stub for each call to a preemptible
function, with an `R_C33_FUNCDESC_VALUE` slot in `.rela.plt`; symbolic
`R_C33_32`, `R_C33_FUNCDESC` and TLS relocations for other modules'
symbols; static TLS offsets in variant I.

The clang driver links Linux programs with lld and compiler-rt, dynamic by
default:

    clang --target=c33-unknown-linux-musl --sysroot=SYSROOT -O2 foo.c

`c33-linux-musl-clang++` uses the same sysroot and links libc++, libc++abi
and libunwind. A landing pad receives the exception pointer in %r4 and the
selector in %r5. The call-frame entries and language-specific tables are
PC-relative, and references to personality descriptors and type info go
through %r15-relative slots in writable data. Libunwind uses musl's
`dl_iterate_phdr` load maps to find the frame tables and recover %r15
when unwinding across modules.

musl builds with clang and lld, libc.so (which is ld.so) included,
configured with `CC="clang --target=c33-unknown-linux-musl"`,
`AR=llvm-ar` and `RANLIB=llvm-ranlib`, from the tree that `linux/musl`
patches; its headers, libraries and the kernel's UAPI headers make a
sysroot without GNU tools (`work/llvm-sysroot`).  That libc.so runs
programs as ld.so on the Linux image, the root image's GCC-built BusyBox
among them.

## Linux on the extended core

`c33mmu-unknown-linux-musl` follows "The C33 Linux ELF ABI" in
`../gcc/ABI.md`. `linux/llvm-toolchain.sh` makes the whole toolchain and
sysroot when `C33_LINUX_TARGET` is `c33mmu-linux-musl`:

    c33mmu-linux-musl-clang -O2 foo.c            PIE, the default
    c33mmu-linux-musl-clang -static-pie foo.c    static PIE
    c33mmu-linux-musl-clang -static foo.c        ET_EXEC
    c33mmu-linux-musl-clang -shared -fPIC foo.c  a shared library

A function that reaches data computes `__dp` into %r15 on entry. An address
bound in the module is %r15 plus a link-time offset, and an imported one is
loaded from a `.refptr.NAME` word in a COMDAT group, one per module. A variable larger than 64 KB goes in `.ldata` or `.lbss`. A function
pointer is an entry address. Atomics are `ll.w`/`sc.w` and `ll.d`/`sc.d` loops, `%tp` is the
thread pointer, and division uses `divremu.w`.

The sixteen SIMD registers have scalar views. A `float` occupies `%sN`
and a `double` occupies `%dN`. Both alias the low lanes of `%vN`. Scalar
loads and stores use the word and double forms of `vld` and `vst`. The
[C33ext calling convention](../gcc/ABI.md#c33ext-scalar-floating-point)
uses slots 0 through 7 for scalar arguments, slot 0 for FP results and
preserves slots 8 through 11 at full width. The `f` constraint
names a scalar register in inline assembly. Integer pairs for `ll.d` and
`sc.d` have their own register class.

lld's `-m c33linux` emulation writes the 16-byte PLT entries of the ABI,
`R_C33_JMP_SLOT` relocations, and thunks for calls that reach farther than
2 MB. RELRO and separate read-only segments are on, and copy relocations are
never used.

## Checks

- `tests/check-encodings.py`: `llvm-objdump`'s decode of all 65536 words
  matches GNU objdump's, and `llvm-mc` assembles GNU's text for all valid
  instruction words back to the same words.
- `python3 tests/scalar.py` runs the machine verifier on calls, branches
  and returns on both cores. It checks scalar arithmetic, FP argument
  slots and overflow to the stack, full-width saves, integer division
  and the integer-only code used for kernel copies and atomics.
- `../tests/abi/run-abi-llvm.sh`: `abi-callee.c` and `abi-caller.c` built by
  clang and GCC 16 in all four combinations agree on all 36 values, and
  `ext-callee.c` and `ext-caller.c` on 91 for vectors, complex numbers and
  bit-fields.
- `tests/torture.py`: of 1,694 sources, those of `gcc.c-torture/execute` in
  GCC and the C files in `tests/`, 1,592 pass at `-O2`, and none fail. 19 call runtime
  functions mini-libc omits (the DejaGnu board for GCC reports them too), 15
  or 16 depend on GCC behaviour clang does not share (GCC-only attributes,
  `__printf_chk` folding), and 68 use GNU C clang does not compile (nested
  functions, VLAs in structs, `__builtin_longjmp`, `__int128`, options of
  other targets).
- `emulator/difftest/run.py --llvm work/llvm-build/bin`: generated programs
  built by clang and run in wremu match the host build; seeds 1-110 at
  `-O2` and 1-30 at `-O0`, `-O1`, `-Os` and `-O3` pass.
- Grifo's `init.app` and `hello`, and Doom (`doom/smoke.py`'s title,
  gameplay and save-load scenarios), built by clang and lld, run.  Doom
  with GCC's flags (`-O2 -mno-long-calls`) renders 14.7 modeled frames a
  second in `doom/benchmark.py`'s spawn scene, GCC's build 15.7.
- `tests/libc-test.py`: musl's libc-test, built by clang against musl
  built by clang and linked statically by lld, then run by
  `linux/upstream-tests/run.py libc --binaries work/libc-test-llvm`: 318 of
  the 340 static programs and math drivers pass.  The 22 others fail the
  same way under GCC, for the causes `linux/upstream-tests/README.md`
  lists (`fork` without an MMU, the OOM fillers, IPv4, `sscanf_long`'s
  8 MB allocation, upstream musl bugs, the `long double` drivers).  With
  the dynamic programs and the dlopen tests' libraries linked by lld as
  well, 441 of 486 passed; the four failures beyond GCC's list
  (`dlopen`, `time`, `tls_align`, `tls_align_dlopen`) were lld and
  call-lowering bugs, fixed since, and pass in a rerun of those programs
  and every TLS test.

For the extended core:

- `tests/vector.py`: every kind of vector operation that clang lowers to the
  instructions of `kv260/MMU.md` 8.12 gives the same results on the CPU
  model of the emulator and on the build machine.
- `tests/check-encodings.py --mmu` compares the decode of all 65,536 words
  with GNU objdump and assembles the valid ones with `llvm-mc`. It also
  alternates scalar instructions with matching SIMD suffixes.
- `../tests/abi/run-abi-mmu.sh` links GCC and Clang callers and callees
  as PIE, static PIE, `ET_EXEC` and against a shared library. It covers
  mixed FP and integer arguments, variadic calls, full-width saves,
  records, vectors, complex numbers, TLS, atomics and large data.
- `../tests/abi/fp-unwind.c` checks that libunwind can recover and resume
  with all four preserved SIMD registers after a callee overwrites them.
- `tests/torture-mmu.py`, in the VM under qemu-c33: of 1,763 sources, ieee
  tests and the C files in `tests/` included, 1,675 pass at `-O2`. 16
  depend on GCC behavior and fail in a clang build for the host too, and 72
  use GNU C clang does not compile.
- libc-test from musl, 485 programs built by clang against musl built by clang:
  the failures are those of the GCC build.
- `linux/musl/tests.sh` with the toolchain of `linux/llvm-toolchain.sh`, run
  by `kv260/tools/mmu-test.py --musl-tests` in wremu-kv260 with four CPUs:
  every program passes, on the GCC-built musl of the image and on musl built
  by clang. These runs use an image with `libc++.so.1`, `libc++abi.so.1`,
  `libunwind.so.1` and `libclang_rt.atomic.so` from the sysroot in
  `/usr/lib`.

The whole FDPIC Linux image, kernel and Buildroot root image, also builds with
this toolchain alone (`linux/llvm-world.sh`; `linux/README.md`, "Building
with LLVM"), and its `boot-test.sh` passes.

The applications and Linux boot through the FLASH, Grifo and `init.app` in
wremu; the compiler-output suites (torture, difftest) run with
`--bare-elf`.
