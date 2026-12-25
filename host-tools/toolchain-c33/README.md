# Modern GNU toolchain for Seiko Epson C33

This directory forward-ports EPSON's C33 support from binutils 2.10.1 and
GCC 3.3.2 to binutils 2.47 and GCC 16.2.

The target contract is [`gcc/ABI.md`](gcc/ABI.md). See the
[emulator guide](../../emulator/README.md) and
[ZIM reader guide](../../zim/README.md) for firmware use.

The [C33 ABI v2 proposal](gcc/ABI-v2-proposal.md) describes a possible
replacement for bare-metal applications, NuttX and Linux, including factory
boot compatibility and the measurements required before adopting it.
It is deferred while we bank ABI-compatible improvements; the current target
contract remains `gcc/ABI.md`.

## Status

The installed `c33-epson-elf-*` toolchain builds and runs the complete
WikiReader firmware.

| Component | Current state |
| --- | --- |
| BFD and ELF | C33 objects, relocations, common sections, local-symbol merging, CTF, plugins, and all three core flags work. |
| gas | C33 Standard, Advanced, and PE assembly, `ext` prefixes, constants, relocations, DWARF location views, and `.cfi_*` call frame directives (GCC's register numbers, return address column 22) work. |
| ld | Links firmware and the upstream C33 suite; init/fini arrays, start/stop symbols, weak references, build IDs, and section GC work. Links FDPIC executables and shared libraries for Linux. |
| objdump/readelf/binutils | Read and disassemble shipped and newly built C33 ELF files. PE disassembly rejects instructions removed from the PE core and words that violate fixed opcode bits. |
| GCC | GCC 16.2 C backend and three libgcc multilibs are complete for the currently supported ABI. |
| GDB | GDB 18.1: `c33-linux-musl-gdb` on the host, `gdbserver` on C33 Linux. Programs, their FDPIC shared libraries and core files, with DWARF unwinding and source lines; breakpoints, software single-step, software watchpoints, stepping through `.plt` into libc, and signal frames (`linux/README.md`, "Debugging with GDB"). |

The exact-source binutils testsuites have no unexpected failures, for
bare metal and for no-MMU Linux (`make -C linux binutils-test`):

| Suite | `c33-epson-elf` | `c33-linux-musl` |
| --- | --- | --- |
| gas | 341 passes, 10 unsupported | 341 passes, 10 unsupported |
| binutils | 238 passes, 18 untested, 17 unsupported | 242 passes, 18 untested, 13 unsupported |
| ld | 484 passes, 13 expected failures, 28 untested, 234 unsupported | 731 passes, 26 expected failures, 28 untested, 205 unsupported |

The Linux linker's expected failures are FRV's and Blackfin's: FDPIC
refuses an absolute address in a read-only segment. `ld-elf/eh5` is one
such case, its personality and LSDA pointers absolute in `.eh_frame`; it
runs only on assemblers with CFI, which FRV's and Blackfin's lack. GCC's execute torture
for Linux runs in Linux in wremu (`linux/README.md`, "GCC and binutils test
suites").

Unsupported cases are generic-suite features not supplied by this target;
they are not hidden C33 failures.

## Improvements within the current ABI

Preserved registers are allocated in ascending order, `%r0` first. Functions
retain the established contiguous `pushn`/`popn` saves through the highest
used preserved register, on all core types. Prefer low registers to reduce
unnecessary saves without adding another frame-lowering implementation.
The argument, result, data-pointer and register-preservation contracts remain
the same, including sixteen-byte call alignment. Rebuilding a component
captures these compiler improvements without migrating its interfaces.

Linux signal entry now emulates a normal call's return-address push:
handlers enter at `SP % 16 == 12`. Assembly entry probes check this before
the C prologue on ordinary and nested alternate stacks. The signal context
layout stays the same.
The kernel's stack-overflow check also uses the active alternate stack's own
lower bound. The newly rebuilt kernel exposed its previous assumption that
every userspace SP belonged to the ordinary stack; the same regression now
passes with the corrected guard and selected compiler.

The selected compiler passes 489 target checks and 50 native-versus-target
generated programs. All 20 old/new ABI cross-call output streams across
`-O0`, `-O1`, `-O2`, `-O3` and `-Os` match the preserved pre-change compiler.
That baseline already has a legacy-caller/modern-varargs mismatch; this
comparison does not claim full historical compatibility. The focused frame
tests likewise retain exactly the baseline's 214 passes and 22 failures in
three nested-function cases. These remain independent correctness issues.
Current logs, rebuilt images and hashes are in `work/abi-simple/`, with the
authoritative target summary in `target-final/gcc.sum` there.

Doom and ZIM have rebuilt with the selected compiler; Doom passes the full
FLASH-to-Grifo-to-launcher benchmark and log-persistence check. The rebuilt
Linux compilers, runtimes, kernel and root filesystem pass the complete
launcher, signal-entry, nested alternate-stack, NPTL/TLS, pthread, atomics,
IPC, C++ exception/cancellation and suspend regression. The unwind library
forces the highest preserved register into its contiguous save block.
These are emulator correctness checks; the selected implementation has not
been timed on physical hardware.

The initial 2026-09-30 experiment combined this allocation-order change
with sparse individual saves on ADV/PE. That additional save implementation
was subsequently removed in favor of the established block-save and unwind
code: correctness and simplicity take priority, and the physical Doom test
did not demonstrate a speedup. The table compares the original baseline,
that discarded experiment, and the selected allocation-only implementation.
All three rebuilt the same ZIM and Doom sources and flags, holding the
existing Grifo and mini-libc archives fixed. Timings are single emulator
runs; the other rows are static image counts. The selected build's modeled
FPS fell by 0.61%, so fewer static saves do not establish a performance win.

| Measurement | Original baseline | Discarded sparse saves | Selected contiguous saves |
| --- | ---: | ---: | ---: |
| Doom controlled E1M1 benchmark | 15.679 FPS | 15.775 FPS (+0.61%) | 15.583 FPS (-0.61%) |
| Doom engine time per frame | 55.474 ms | 55.091 ms | 55.867 ms |
| ZIM words summed across static push sites | 1,860 | 1,517 | 1,517 |
| Doom words summed across static push sites | 1,353 | 995 | 997 |
| ZIM text size (`size`) | 318,525 bytes | 318,497 bytes | 318,497 bytes |
| Doom text size (`size`) | 245,129 bytes | 245,033 bytes | 245,017 bytes |

The physical WikiReader test used the baseline and discarded sparse-save Doom binaries with
the same existing Grifo, launcher and WAD. One completed ten-second run per
build measured 16.069 FPS before and 16.063 FPS after (-0.038%); engine time
was 53.548 ms versus 53.572 ms per frame. Both runs had identical scene,
clock and SDRAM settings, no input or scene changes, and no measurement-window
card I/O or errors. This pair shows essentially unchanged hardware performance;
it does not establish either a speedup or a regression at this scale. Repeated
runs would be needed to assess such a small difference. The raw log and parsed
results are archived in `build/abi-compatible-card/hardware-859168e77f71/`.

The push-site counts sum `N + 1` for each disassembled `pushn rN` and one
for each `push rN`, including handwritten saves and unchanged libraries.
Count each decoded instruction once, ignoring the repeated mnemonic in
objdump's annotation column.
They are static counts, not execution frequencies, stack high-water marks
or application speedups. ZIM has been rebuilt; its runtime performance
has not been measured in this comparison.

Before/after compilers, binaries, disassembly and verification logs are
retained under `work/abi-compatible/`. Controlled Doom logs and exact image
hashes are in `build/doom/trace-t7_kdxi9` (before) and
`build/doom/trace-sow58sc6` (discarded experiment). The selected build's
matching log and hashes are in `build/doom/trace-qj05g8z4`.
Reproduce the controlled comparison with
`doom/trace-benchmark.py WAD --app IMAGE --map MAP`.

## Build and install

Use one prefix for binutils, GCC, and libgcc:

```sh
# From the repository root.
host-tools/toolchain-c33/binutils/build.sh host-tools/toolchain-c33/work
host-tools/toolchain-c33/gcc/rebuild.sh
host-tools/toolchain-c33/gdb/build.sh            # c33-linux-musl-gdb
```

The result is installed under:

```text
host-tools/toolchain-c33/work/install/
```

`gcc/rebuild.sh` is preferred over the bring-up-only `gcc/build.sh`: it
builds and installs the compiler and forcibly refreshes every libgcc multilib.

Firmware Makefiles use this installation by default, so `make <target>` needs
no toolchain argument. Set `TOOLCHAIN_BIN` to select a different one, such as
`host-tools/toolchain-install/bin` for the original EPSON compiler.

Clean the relevant firmware component when switching toolchains or ABI flags;
Make does not encode compiler identity or flag changes in object-file
dependencies. For a complete firmware rebuild, build
`samo-lib/{mini-libc,fatfs,drivers,grifo}`, then `wiki` and `zim` in that
order. Rebuild Grifo before running host reader tests: cleaning it removes
the generated `grifo.h`. The emulator's `samo-lib/mbr/flash.rom` build needs
gawk; physical devices retain their factory flash.

## Validation against the original toolchain

The original toolchain installs to `host-tools/toolchain-install/`:

```sh
make toolchain
```

It remains an assembler and ABI oracle. The modern assembler comparison covers:

- 86 hand-written firmware assembly sources: identical `.text`, `.data`,
  relocations, `e_machine`, and C33 core flags;
- 143 sources emitted by GCC 3.3.2: identical `.text`; and
- 20 local-relocation spelling differences that link to identical code.

Run it with:

```sh
host-tools/toolchain-c33/tools/compare-with-oracle.sh
```

Compare sections and linked results, not complete object files: modern and
legacy ELF containers legitimately differ in section and symbol-table layout.

Additional independent checks are:

- cross-linked old/new ABI probes in `tests/abi/`;
- GCC's standard DejaGnu drivers in `tests/dejagnu/`;
- generated native-versus-C33 execution in `emulator/difftest/`; and
- full firmware boot and UI comparison in `emulator/`.

## Supported target contract

- The target triplets include `c33-epson-elf` for bare metal,
  `c33-linux-musl` for FDPIC on Linux without an MMU, and
  `c33mmu-linux-musl` for the extended core's Linux ELF ABI.
- cores: `-mc33`, `-mc33adv`, and `-mc33pe`;
- PE is the WikiReader core and uses strict natural alignment;
- `-mno-long-calls` selects direct short calls when range permits;
- `-medda32` selects absolute data addressing; the alternative is C33
  `%r15`-relative data addressing;
- comments use `;`, symbols have no leading underscore, and ELF uses
  `EM_SE_C33` (107);
- core type is recorded in ELF `e_flags`, and incompatible core objects do
  not link;
- PE software division uses the C33 libgcc helpers because the PE core
  omits the older divide-step instructions.
- on the Linux targets, single-precision add, subtract, multiply, divide,
  compare and integer conversion come from `libgcc/config/c33/sfp-fast.c`:
  fast paths for normal operands, `mltu.w` for the products and a Newton
  reciprocal for the quotient, in front of the soft-fp routines for the
  rest, with results bit-identical to soft-fp.

`c33-linux-musl` is the same backend configured by `gcc/config/c33/linux.h`,
building FDPIC ELF for no-MMU Linux with shared libraries: `-mcore=c33pe
-mfdpic` and short calls by default, with the FDPIC rules in
[`gcc/ABI.md`](gcc/ABI.md). A direct call never leaves its module (a call
to another goes through the module's `.plt`), and a short call reaches 2 MB
either way; `ld` reports a call out of reach, and a bigger module needs
`-mlong-calls`. It defines `__linux__`, `__unix__`, `__uClinux__`
and `__FDPIC__`, and uses glibc's `<stdint.h>` type conventions. Its `ld`
defaults to the `c33fdpic` emulation (`elf32-c33fdpic` output), which writes
`.plt` entries, function descriptors, dynamic relocations and the `.rofixup`
list executables relocate themselves with; a program links against musl's
`libc.so` and runs under it, as `/lib/ld-musl-c33.so.1`. `binutils/build.sh`
and `gcc/rebuild.sh` build it with `C33_TARGET=c33-linux-musl`;
`linux/toolchain.sh` supplies the sysroot.

See [`gcc/ABI.md`](gcc/ABI.md) for registers, frames, arguments, returns,
variadic forwarding, relocations, instruction extension, and exception rules.

### Integer division on the extended Linux core

The MMU build of `libgcc_s.so.1` checks `HWCAP_C33_DIVREM` at startup.
The four signed and unsigned 32-bit quotient and remainder helpers use
[`divremu.w`](../../kv260/MMU.md#87-unsigned-division) when available.
Existing applications that import these helpers can benefit without
recompilation. Older kernels and bitstreams use the software loop.

On `c33mmu-linux-musl`, static `libgcc.a` also checks the capability.
Relink libraries that embed these routines to pick up the change.
FreeType and OpenSSL in the KV260 image both link this way. The
archive shares one software loop between the five entry points. It
works before constructors run and when the program lacks `getauxval`.
Other static targets keep their existing wrappers.

Build the runtime check with the cross-compiler and run it in C33 Linux.

```sh
for kind in static shared; do
    c33mmu-linux-musl-gcc -O2 -Wall -Wextra -${kind}-libgcc \
        -o divbench-$kind host-tools/toolchain-c33/tests/divrem.c
done
```

Each program checks boundary values and 32,768 pseudorandom inputs, then
times batches of signed and unsigned division. `--quick` shortens
the batches for RTL simulation. To test another build without installing it,
run `LD_LIBRARY_PATH=/path/to/library ./divbench-shared` inside the guest.

In the 190 MHz RTL model the quick test with the compact divider
object reduced unsigned 32-bit division by a small divisor from
1,399 to 297 ns per operation. Signed division went from 1,396 to
383 ns. Both timings include the call and loop overhead. The full
test passed in the emulator under kernels with and without the
divider capability.

On the 190 MHz KV260 we ran the same executable with both libraries
on a bitstream with the divider. These times include the call and
benchmark loop, averaged over 32,768 operations. The small divisor
ranges from 1 to 256. The full-width test uses odd divisors.

| Input | Old unsigned | New unsigned | Old signed | New signed |
|---|---:|---:|---:|---:|
| 16-bit / small | 781 ns | 270 ns | 803 ns | 351 ns |
| 32-bit / small | 1,491 ns | 354 ns | 1,479 ns | 441 ns |
| 32-bit / 32-bit | 383 ns | 226 ns | 424 ns | 316 ns |

### Single precision on the extended Linux core

Both the shared and the static MMU libgcc check `HWCAP_C33_BINARY32`
during startup. They use the [six hardware operations](../../kv260/MMU.md#88-single-precision-arithmetic)
for arithmetic and signed integer conversions when available. This
also works for libraries that link their own copy of libgcc, including
Mesa. These need a relink to pick up the change. Before startup, on
older cores, or when the program doesn't provide `getauxval`, these
routines still use the software implementation.

On every C33 core, GCC can branch on a single-precision comparison
with zero using integer instructions. Doubling the bit pattern tests
for either zero. Ordered comparisons use ranges that include the
appropriate infinity and exclude NaNs. Other floating-point comparisons
and double precision still use libgcc. To check all six comparisons
with zero and between variables, run `compare-sf` in C33 Linux.

```sh
c33mmu-linux-musl-gcc -O2 -o compare-sf host-tools/toolchain-c33/tests/compare-sf.c
```

Build both variants, then run each in C33 Linux. The default test
compares 214,104 results per binary against the emulator's integer
model, including subnormals, NaNs, infinities and conversion boundaries.
`--bench` times normal inputs with a checksum for each operation.

```sh
for kind in static shared; do
    c33mmu-linux-musl-gcc -O2 -Wall -Wextra -${kind}-libgcc \
        -o sf-$kind host-tools/toolchain-c33/tests/binary32.c
done
```

### Compiling for a known binary32 core

`-mbinary32` is opt-in and requires `-mc33mmu`, the default core
of the MMU Linux compiler. It defines `__C33_BINARY32__` and emits
the six instructions directly. These instructions bypass the libgcc
feature check. Only run such code on a CPU with `HWCAP_C33_BINARY32`.
`-mno-binary32` restores the default. The calling convention stays
the same, so the two builds can call the same libraries.

```sh
c33mmu-linux-musl-gcc -O2 -mbinary32 -o sf-native \
    host-tools/toolchain-c33/tests/binary32.c
```

The native test uses C operators and checks 200,844 results. It skips
casts to `int` outside the defined C range. The libgcc test above
covers saturation for those inputs.

### Counting leading and trailing zeros

`-mzcount` lets GCC use `clz.w` and `ctz.w` for 32-bit counts on
`-mc33mmu`. It defines `__C33_ZCOUNT__` and leaves the ABI unchanged.
Use it for a known target or a translation unit selected after checking
`HWCAP_C33_ZCOUNT`. The default still works on older cores.

```sh
c33mmu-linux-musl-gcc -O2 -mzcount -o zcount \
    host-tools/toolchain-c33/tests/zcount.c
```

The test checks 8,448 results, including zero inputs. At the C level
guard a call to `__builtin_clz` or `__builtin_ctz` if its argument can
be zero. The hardware defines both zero results as 32.

## Layout

```text
binutils/build.sh           pristine binutils 2.47 build/install
binutils/files/             C33 BFD, gas, ld, opcodes, and testsuite sources
gcc/rebuild.sh              complete GCC 16.2 and libgcc build/install
gcc/files/                  C33 GCC backend sources
gcc/patches/                GCC's own files patched: fixes, and the port's registration
gcc/ABI.md                  target ABI and ISA contract
gcc/README.md               GCC-specific status and validation
gdb/build.sh                pristine GDB 18.1 build/install for this host
gdb/files/                  the C33 GDB target (arch/, features/c33/ target descriptions),
                            Linux ABI, FDPIC shared libraries, gdbserver
gdb/patches/                GDB's own files patched for the C33 target and gdbserver
tests/abi/                  old/new cross-link tests
tests/dejagnu/              standard GCC board and runner
tests/DEJAGNU-TODO.md       current test and feature backlog
tools/prepare-source.sh     makes a source tree exactly its tarball and this repo
tools/check-tls-slot.sh     checks GCC's TLS slot against the kernel's
tools/compare-with-oracle.sh assembler comparison
```

Build trees live under `host-tools/toolchain-c33/work/` (in the VM,
`~/wr-linux/toolchain/`) and are disposable. The maintained target sources
live under `binutils/files/`, `gcc/files/` and `gdb/files/`, the port's own
files, and `binutils/patches/`, `gcc/patches/` and `gdb/patches/`, its changes
to upstream's; GDB's tree also takes binutils' BFD and opcodes, files and
patches. Every build makes its source tree exactly the tarball plus those
(`tools/prepare-source.sh`): when they or the tree have changed since it
last ran (by each file's size and time), a fresh tree is made from them and
synced in by content, so files whose contents are unchanged keep their
timestamps and nothing edited in the tree survives. Installs are stripped
(`install-strip`), and the Linux compiler's first pass is removed once the
final one is installed.
