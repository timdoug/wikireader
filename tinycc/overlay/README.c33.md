# The Epson C33 PE target

This checkout adds a C33 PE backend to TinyCC: `c33-gen.c` generates code
and `c33-link.c` relocates it. Two targets use it, both compiling C **on a
WikiReader**, so the compiler runs on the C33 as well as generating code for
it:

- `c33`, no-MMU Linux with musl: FDPIC code, executables and `tcc -run`
  (below, "Linux").
- `c33-nuttx`, NuttX: absolute addresses, `tcc -run` only, through
  `c33-run.c`. A compiler built with `CONFIG_TCC_NUTTX` runs on NuttX and
  targets it.

## Linux

The code follows GCC's `-mfdpic` (`gcc/ABI.md` in the C33 toolchain), so
tcc's objects link with GCC's and GNU ld's in either direction. `%r15`
holds the module's data pointer, and each function saves the value it was
entered with in its frame. Every address the code needs is loaded from a
word in `.data` through `%r15` (`R_C33_DH`/`R_C33_DL`): an `R_C33_FUNCDESC`
word for a function, which makes its address that of its descriptor
{entry point, `%r15`}, and an `R_C33_32` word for anything else. A call
loads `%r15` and the entry point from the descriptor and puts the caller's
`%r15` back afterwards; a call to a static function is a direct
`ext; call` and keeps `%r15`. A function's address in initialised data is
`R_C33_FUNCDESC` too, and `.init_array` holds entry points.

An executable has GNU ld's layout: one text and one data segment, `.got` at the start of the data segment and `__dp` there, the
canonical descriptors of the program's functions in `.got`, and the words
holding the program's own addresses listed in `.rofixup`, ending with
`__dp`, which musl's `crt1.o` translates through the load map. Addresses in
shared libraries are `R_C33_32` and `R_C33_FUNCDESC` dynamic relocations,
without copy relocations, and `crt1.o`'s call to `__libc_start_main` goes
through a `.plt` entry whose `.got` pair an `R_C33_FUNCDESC_VALUE`
relocation fills. The kernel reads the stack size from `PT_GNU_STACK`:
32 KB, GCC's default, or `-Wl,-z,stack-size=N`. The arithmetic and floating-point helpers
come from the compiler runtime, `TCC_LIBGCC`: GCC's `libgcc_s.so.1`, or
compiler-rt's `/usr/lib/libclang_rt.builtins.a` on a system built by clang
(`C33_COMPILER_RT` defined).

`tcc -run` lays the sections out in memory with the same descriptors and
`%r15`-relative words, and `__dp` is the start of the writable sections, `main`
is called through a descriptor, and `dlsym` returns the descriptors of the
C library's functions.

The Buildroot package (`linux/buildroot/external/package/tinycc` in the
WikiReader repository) builds a `c33-tcc` for the build machine to compile
tcc's runtime, `libtcc1.a` and `runmain.o`, then tcc itself with GCC, and
installs musl's headers and start files with it.

## NuttX

The NuttX side of that port -- the NSH command, the target headers, the
runtime the generated code links against and the application build -- is not
here. It lives in `apps/interpreters/tinycc`, which finds this checkout
through `CONFIG_INTERPRETERS_TCC_SRCDIR`; see its README for building,
running and self-hosting. It compiles and runs C on the physical device --
the `selftest` command's `tcc` case is one of the five languages in the
device's own benchmark log -- but every timing below is from the emulator.

## Coverage and limits

Tested: preprocessing and headers; signed/unsigned 8/16/32-bit types; 64-bit
integer arithmetic; pointers, arrays, globals and BSS; function pointers;
recursion; short-circuit expressions; loops and switches; bitfields; structs
passed/returned by value; variadic calls/functions; variable-length arrays;
frames past the local-addressing bias; allocation and string routines;
`printf`; ELF object save/reload; compiler errors and unresolved symbols;
repeated invocations; Ctrl-C while running.

Single/double precision and 64-bit `long double` use GCC's software floating
point routines. Tests cover arithmetic, conversions, NaNs, infinities,
negative zero, and interoperability with GCC's floating-point calling
convention.

Inline assembly, packed/over-aligned types, TLS, constructors/destructors,
shared libraries and a full installed C sysroot are not supported. The
runtime exports the functions declared in the application's `include`
directory plus the GCC integer arithmetic helpers. Unsupported generated
operations report errors. This is not yet a general-purpose replacement for
the GCC toolchain. There is no standalone NuttX executable loader: use
`tcc -run` for both sources and objects.

## Backend notes

`c33-gen.c` emits instruction halfwords directly. Its allocator uses r4-r9,
r0 and r1 are saved scratch registers, r3 is a saved frame pointer and r2 a
saved copy of it, biased 8 KB lower. The
floating-point allocator uses r10:r11 and r12:r13 as disjoint register pairs;
function calls and returns transfer floating-point results through r4:r5. GCC's
data pointer in r15 is preserved. Outgoing call stacks are 16-byte aligned;
natural scalar alignment is four bytes, including `long long`.

The biased copy exists because the extension-prefixed `[%rN+disp]`
displacement is unsigned, and locals live below the frame pointer. Addressing
them from r2 turns a seven-instruction address computation, which also had to
save and restore the flags for 64-bit carry/borrow chains, into one prefix and
the access. A frame deeper than the bias still computes the address in r2 and
rebuilds it afterwards, still under the saved flags. `regression.c` covers
that path with a 10 KB frame whose 64-bit accumulator also lives out there.

Two more encodings follow from the same observation that a prefix is an
instruction. A branch is a prefix and the instruction, with the patch chain
held in the field the displacement will occupy, so a chain offset and a branch
distance are both 21 bits; a backward jump that already knows a nearby target
drops the prefix entirely. And a call whose arguments are all word-sized
scalars already in memory loads them straight into r6-r9, because no such load
can overwrite a value a later one still has to read; the general path below it
still parks arguments in an outgoing scratch area first.

Locals stay in memory and every use reloads them, which is the largest cost
left, but caching what the registers hold does not pay for itself. Tried and
measured: track the frame slot in each register, drop the entry on any write
to that register, any store that could alias, every call, and every branch
and label, then turn a reload of a slot still in a register into a move. Only
**9%** of local loads hit. A static scan suggests 32%, but it misses that the
core is two-address, so the arithmetic consuming a loaded value overwrites
the very register holding it. The generated compiler came out 1.1% smaller on
identical source, and `tcc -selfhost` plus a rebuild came out **3.4% slower**:
the tracking itself is code in the compiler, and in the second generation
that code is unoptimised output of this backend, so it costs more than it
saves. Reclaiming those reloads needs real register allocation, not a
peephole - and on this benchmark any allocator has to be cheap enough to pay
for its own compilation twice.

`c33-link.c` implements ELF32 RELA data relocations and C33 H/M/L address
relocations. Objects use machine number 107 and the PE flag `0x50000000`, and
can be linked with the existing GNU C33 linker. GCC objects that use other
relocation types are not accepted by the in-memory linker.

The calling convention includes the unusual r9:r10 `long long` argument pair.
A double at the same position goes on the stack and leaves r9 available.
Scalar and aggregate arguments use independent register/stack streams. GCC
callers duplicate the last named variadic parameter in registers
and on the stack; anonymous arguments follow on the stack. TinyCC does not
implement GCC's `__builtin_apply` forwarding extension.

`c33-run.c` links into allocated SDRAM without mmap/mprotect. The current
NuttX board runs that memory uncached. Enabling instruction or data caches
later will require an appropriate synchronization step before executing
generated code.

## Bootstrap speed

Rebuilding the compiler with the compiler it just produced takes about 52
seconds of guest time, against 24 for the same
source under the GCC-built compiler, because this backend performs none of
GCC's optimizations. Time those stages through the WikiReader's FLASH/card
boot, not a direct ELF boot: the latter leaves the SDRAM controller
unprogrammed and its wait states unmodeled, which flatters every measurement
by roughly a factor of four. The board README has the measured breakdown.
Those numbers were taken with the port's clock set to the 48 MHz crystal;
MCLK is 60, so they run about a quarter long.

## Validation

`tests/c33/run-abi.py` builds a host `c33-tcc` with the standard TinyCC
configure and Makefile, then executes all four GCC/TinyCC caller/callee
combinations under wremu. It covers narrow and wide structs, hidden result
pointers, register overflow, 64-bit arguments, variadic calls and callbacks.
Logs and images go under `build/wikireader/tinycc-*`. The host compiler has
additionally compiled the integer and ABI fixtures under AddressSanitizer and
UndefinedBehaviorSanitizer.

```sh
python3 tinycc/tests/c33/run-abi.py
```

The on-device tests -- native compilation, object save and reload, error
recovery, and three self-hosted compiler generations compared byte for byte
-- are driven from the board and described in
`apps/interpreters/tinycc/README.md`. No physical device, card, or files in
the WikiReader checkout were modified for this port.
