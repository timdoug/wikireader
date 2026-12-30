# Unaligned loads and stores on the extended core

This is the plan for a feature that is not implemented. When it is done,
move the rules to `MMU.md` and delete this file.

## Goal

In extended mode, a halfword or word load or store (`ld.h`, `ld.uh`, `ld.w`)
in ordinary memory works at any byte address, at full speed inside a 16-byte
line. Today the core raises vector 6 and Linux sends `SIGBUS`.

Reasons:

- Firefox is developed and tested on x86 and ARM, where unaligned accesses
  work, so mistakes go unnoticed. SpiderMonkey had two:
  `DataView` accesses in Ion and comparisons with short constant strings.
- Correct code is slow. With strict alignment, a compiler loads a word of
  unknown alignment one byte at a time, in about 10 instructions.

The extended core is one target that moves as a whole, without a `%cpuid`
bit, an HWCAP bit or a fallback path. PE mode and the S1C33E07 keep vector 6, so
WikiReader code stays aligned.

## Rules to implement

| Access | Behavior |
| --- | --- |
| Halfword or word in cached RAM, any address | Works. Postincrement, displacement and `%sp` forms included |
| The same across two lines | Works. Two accesses, so another CPU can see one half of a store |
| The same across two pages | Works. Both pages are translated and checked before a register or a byte of memory changes |
| Page fault on the second page | Vector 4. FAR holds the first byte on that page. The instruction restarts from its first prefix |
| Unaligned, outside cached RAM (I/O, internal RAM) | Vector 6, after translation |
| `ll.w`, `sc.w`, `ll.d`, `sc.d`, `fill.w`, `copy.w`, `copy565.w`, the destination of `copyu.w` | Vector 6, unchanged |
| `pushn`, `popn`, calls, exception frames with an unaligned `%sp` | Unchanged |
| Read-modify-write byte instructions | Unchanged |

An aligned access stays a single access. An unaligned store has no atomicity
across a line. `copyu.w` stays, since one instruction moves 16 bytes.
`align1` to `align3` stay too: existing code contains them.

## What the RTL has now

From reading the code, not from a trial:

- `rtl/c33_core.sv`: `misaligned` (near line 1199) uses `data_low`, a 2-bit
  sum that is ready early, and feeds `sync_exception`. This is the check to
  relax for `x_size` of `HALF` and `WORD` when `ext_mode` is high. Whether an
  access crosses a line needs the low **four** address bits.
- Read data arrives right-justified (`d_rdata`), so the memory side rotates
  and the core only extends the sign.
- **Quad loads already work inside a line.** `kv260/rtl/kv260_smp.sv` (near
  line 777) computes `line >> {load_addr[3:0], 3'b0}` on the whole 128-bit
  line.
- **Quad stores need one change inside a line.** `s_lanes` shifts the byte
  lanes by all four address bits. `s_shifted` *shifts* the word by
  `addr[1:0]` and repeats it four times, which drops the high bytes of an
  unaligned word. A rotate by the same amount puts each byte in its lane.
- The single-core L1 is `rtl/wikireader_sdram.sv` (near lines 253 and 261).
  It selects one word and then shifts by `addr[1:0]`, so a select over
  eight bytes has to be added. The PE systems use this file too. The quad is the main
  target; do this one second.
- I/O and internal RAM in `kv260/rtl/kv260_c33_linux.sv` shift by
  `addr[1:0]` within one word. With the rules above, an unaligned access
  there raises vector 6 first.
- For two accesses in one instruction, `X_PAIR` (`ll.d`, `sc.d`) shows the
  sequencing, and `X_COPY_TAIL` with `copy_probe` and `d_probe` shows how to
  check a second page before a write. `LINE_STORE_BANKS`, indexed with
  `d_paddr[31:28]`, tells RAM from I/O.

An access that crosses a line can take extra clocks. An aligned access must
not. If the clock suffers, delay every unaligned access by a clock and leave
the aligned path as it is.

## Order of work

### 1. Tools

The compilers built before the fixes of 2026-12-30 were deleted. The RTL
tests assemble `rtl/mmu_test.S` with `c33-epson-elf-gcc`, so build the
bare-metal toolchain first (`host-tools/toolchain-c33/README.md`). The Linux
toolchains and the LLVM sysroot are used in the later steps
(`linux/toolchain.sh`, `linux/toolchain-mmu.sh`, `linux/README.md`).

### 2. Timing trial

This decides the design, so do it before the emulators and compilers.

1. Add the in-line case: the relaxed check, the rotate in the store path and
   the line-crossing detection.
2. Route it for four cores at 160 MHz, in one Vivado run of about 50 minutes
   (`kv260/README.md`, "Build and timing"). The last 160 MHz image
   (`quad-160-atomic64`) has 0.085 ns of setup slack.
3. If it fails, read the worst paths in `timing.rpt`. Route the tree without
   the change only if they don't show the cause: the NaN change (`501d0bcb`)
   is also newer than that image.

Continue when 160 MHz is met without a loss on aligned accesses.

### 3. Emulators

- `emulator/src/c33.c`: `misaligned()` near line 528, called by `rd()` and
  `wr()`. Both translate one address today. A page crossing needs two
  translations before the access, and `undo_record()` for both halves.
  `emulator/tools/test_mmu.c`, `test_misaligned()`, checks that a "misaligned
  access keeps the PE rule" and has to follow the new rules.
- `host-tools/qemu-c33/files/target/c33/translate.c`: `access_memop()` sets
  `MO_ALIGN`. Remove it there only. The atomics and line instructions have
  their own checks. Rerun `binfmt.sh` after a rebuild.
- `host-tools/qemu-c33/lockstep/fuzz.py`: generate unaligned addresses, so
  qemu and wremu are compared.

### 4. RTL

Finish the line and page crossings, then the single-core L1. Tests:

- `rtl/mmu_test.S` near line 2178 expects vector 6 for an unaligned `ld.w`.
  Replace it with the cases in the table below. `make -C rtl test-mmu`
  compares the RTL with wremu under random stalls.
- `make -C kv260 LINUX_CORES=4 test-smp-stress` and `test-window` for the
  caches. Add unaligned accesses to the stress test.
- `rtl/reference.c` near line 208 covers PE mode and must still trap.

| Case | Addresses |
| --- | --- |
| Every offset in a line, both sizes, load and store, signed and unsigned | 0 to 15 |
| Line crossing with both, one or neither line in the cache | 13, 14, 15 |
| Page crossing: first page faults, second page faults, both valid | 4093 to 4095 |
| Second page read-only for a store: memory and base register unchanged | 4095 |
| Two pages with unrelated frames | 4094 |
| Prefixes, postincrement, delay slot, base equal to destination | any |
| Store, then a load that overlaps it in part, through the store queue | any |
| Unaligned access to I/O and to internal RAM: vector 6 | any |
| Unaligned `ll.w`, `sc.w`, `ll.d`, `sc.d`, `copy.w`: vector 6 | any |

### 5. Compilers, for the MMU target only

- GCC: `STRICT_ALIGNMENT` is 1 in `gcc/config/c33/c33.h`. Make it depend on
  the MMU target, and check `SLOW_UNALIGNED_ACCESS` and the inline block
  copies in `c33_expand_cpymem()`.
- LLVM: override `allowsMisalignedMemoryAccesses()` in `C33ISelLowering.cpp`
  for `hasMMU()`, for `i16` and `i32` and for the two words of a double.
- In both, `ll.d`, `sc.d` and the 16-byte instructions still require real
  alignment. Add a test that a 4-byte `memcpy` from a `char *` is one `ld.w`.
- Rebuild libc, libgcc or compiler-rt, libc++ and the Rust library.

### 6. Software

- Linux: select `HAVE_EFFICIENT_UNALIGNED_ACCESS` with the MMU, and drop the
  byte loops for 2-, 4- and 8-byte copies in `asm/uaccess.h`. Vector 6 stays
  a `SIGBUS` for the cases that still trap.
- SpiderMonkey: `SupportsUnalignedAccesses()` and
  `SupportsFastUnalignedFPAccesses()` return true. Then remove
  `SupportsDirectDataViewAccess()` and the other changes to shared code that
  test for it (`spidermonkey/patches/0004`). `irregexp` can then compare
  several characters at once.

## Done when

- The directed tests above pass on the RTL, with the same results in wremu,
  qemu and the RTL.
- The quad meets 160 MHz, and the benchmarks for aligned code are unchanged.
- `mmutest`, `spidermonkey/tests/ion.js` and `./test.sh jit jit-test dataview`
  pass with the SpiderMonkey workarounds removed.
- The statement in `MMU.md` section 8.2 that the alignment requirements of
  memory accesses are unchanged is replaced by the new rules.

Measure before and after: a loop of unaligned word loads, `memcpy` with
unaligned pointers, a PNG decode and `spidermonkey/tests/bench.js`.
