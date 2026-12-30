# C33 MMU extension

Draft specification for a memory management unit, a user/supervisor
privilege split and load-linked/store-conditional atomics on the KV260 C33
core. The core has two personalities, selected at reset. PE mode is the
C33 PE exactly, for Grifo, Grifo applications, NuttX and the no-MMU Linux
port. Extended mode adds the features below for an MMU kernel. The
original WikiReader keeps the plain PE.

**Compatibility promise.** PE mode runs original WikiReader images
unchanged. Extended-mode Linux runs the documented legacy FDPIC binary set
(section 11.2); existing Go binaries require PE mode or a rebuild.

References: C33 PE Core Manual (`s1c33.pdf`) sections 2, 5.14 and 6.3,
and the S1C33E07 manual (`id001580.pdf`) for reserved special registers;
`emulator/src/c33.c` for the PE behaviour as modelled;
`linux/overlay/arch/c33/kernel/irq-entry.S` for the current kernel entry;
`linux/overlay/arch/c33/include/uapi/asm/tls.h` for the TLS slot.

## 1. Summary

| Feature | Mechanism |
| --- | --- |
| Personality | PE or extended, selected at reset by the board |
| Privilege | PSR.U bit; user mode traps privileged instructions |
| Stacks | Banked SP: user SP and supervisor SP, switched on exception entry and `reti` |
| Translation | 32-bit virtual to 32-bit physical, 4 KiB pages and 4 MiB megapages, RISC-V Sv32 page table format, hardware walker |
| Address spaces | 8-bit ASID, global mappings |
| TLB maintenance | `tlbi.va`, `tlbi.asid`, `tlbi.all` |
| Ordering | `fence` |
| Atomics | `ll.w`, `sc.w`, `ll.d`, `sc.d` |
| Thread pointer | `%tp`, user-accessible special register |
| Faults | Precise and restartable, vector 4 (page fault) and vector 5 (privilege violation) |
| Legacy binaries | Kernel emulation of the compilers' interrupt-masking atomics, and a mapped TLS slot page |

## 2. Personalities

The personality is an input to the core, sampled at reset. On the KV260
the ARM loader sets it in a fabric control register before releasing the
C33 from reset.

### 2.1 PE mode

The core is a C33 PE. Decode, special registers, PSR, exception frames and
vectors match the PE manual and the WikiReader machine in wremu:

- Every encoding from this document raises the undefined instruction
  exception (vector 3).
- Writes to unimplemented special registers (4-7, 9, 12-14) execute as
  NOPs (PE manual, `ld.w %special,%rs`).
- PSR bit 12 and other undefined PSR bits read as zero, in `ld.w %psr`,
  `reti` and every other PSR write.
- Vectors 4 and 5 are never raised.

The unchanged WikiReader image, Grifo and no-MMU Linux run in PE mode.

### 2.2 Extended mode

Everything in sections 3-9 applies. The reset state is supervisor mode
(PSR = 0), translation off (MMUCR = 0) and both stack pointers undefined
until written. Extended mode is for software written for it; programs
that write unimplemented PE special registers or put arbitrary values in
reserved PSR bits behave differently there.

The extended personality is a property of the machine. The supervisor
can read optional instruction features from `%cpuid`. Linux reports them
to user programs through `AT_HWCAP`.

### 2.3 Encoding and register choices

- Every new instruction uses an encoding that's unassigned on all C33
  cores (PE, STD and ADV). The 546 original encodings were checked
  against `c33-epson-elf-objdump`. The binutils test in
  `host-tools/toolchain-c33/tests/align.py` checks all 864 optional
  instruction encodings with and without the MMU ELF flag.
- The new special registers use numbers the PE does not implement. Numbers
  4-7 and 9 are the ADV core's LCO, LSA, LEA, SOR and DP; 12 is
  unassigned; 13 and 14 are already named `%usp` and `%ssp` in binutils.
- The new vectors use numbers the PE manual lists as reserved (4 and 5).

## 3. Privilege

### 3.1 PSR.U

PSR bit 12 is U. U = 1 is user mode, U = 0 supervisor mode.

U changes only through exception entry (cleared) and `reti` (restored from
the popped PSR). `ld.w %psr,%rs` leaves U unchanged in both modes.

### 3.2 Privileged operations

In user mode the following raise a privilege violation (vector 5,
FSR.CAUSE = 8) before any state changes:

- `psrset 4`, `psrclr 4` (IE); section 9.4 covers existing binaries
- `ld.w %psr,%rs` writing a different IE or IL value; N, Z, V and C are
  written normally
- `ld.w %sreg,%rs` and `ld.w %rd,%sreg` for TTBR and every register in
  section 6 except `%tp`
- `reti`, `retd`, `brk`, `halt`, `slp`
- `tlbi.va`, `tlbi.asid`, `tlbi.all`

`int 0` to `int 3`, `fence`, `ll.w`, `sc.w`, `ll.d`, `sc.d`, the byte
alignment instructions when present, `ld.w %rd,%psr` and both
directions of `%tp` are allowed in user mode. Linux uses `int 0` for
system calls and `int 3` for breakpoints.

Access to device registers is controlled by the page tables (U = 0 on
those mappings), not by a separate I/O privilege check.

### 3.3 Banked stack pointer

The core holds two stack pointers, USP and SSP. `%sp` in every instruction
(push, pop, call, `[%sp+imm]`, `add %sp`, `ld.w %sp,%rs`) refers to USP when
PSR.U = 1 and to SSP when PSR.U = 0. Supervisor code reads and writes the
user bank through `%usp` (special register 13). `%ssp` (special register 14)
is the supervisor bank and is the same register as `%sp` in supervisor mode.

At reset `%sp` is SSP. The PE rule that masks NMI until the first
`ld.w %sp,%rs` applies to SSP.

## 4. Exceptions

### 4.1 Entry

Every exception and interrupt that uses the stack frame (vectors 2-255)
runs in two phases. The check phase changes no state:

1. Translate SSP - 4 and SSP - 8 for a supervisor store. The two words
   can lie in different pages.
2. Read the vector word, the physical word at TTBR + vector * 4.
3. When MMUCR.E = 1, translate the vector word as a supervisor
   instruction fetch.

If any check fails, a double fault (section 4.5) is raised with
every register, both stack pointers, PSR and memory unchanged. Otherwise
the commit phase runs:

4. `old = PSR`; `PSR.U = 0` (`%sp` is now SSP)
5. `SSP -= 4; [SSP] = return PC`
6. `SSP -= 4; [SSP] = old`
7. `PSR.IE = 0`; for a maskable interrupt `PSR.IL = level`
8. Clear the LL reservation (section 8)
9. `PC = vector word`

The frame is the PE frame. It is written to the supervisor stack
regardless of the interrupted mode, so the interrupted user `%sp` may be
any value. The return PC rules of the PE are unchanged for existing
exceptions (section 6.3 of the PE manual); section 5.4 defines it for
page faults.

### 4.2 `reti`

In supervisor mode:

1. `pc = [SSP + 4]`, `psr = [SSP]`, `SSP += 8`
2. `PSR = psr` (U included), `PC = pc`
3. Clear the LL reservation

If the restored PSR has U = 1, `%sp` is USP from the next instruction on.

A return to user mode is: build the frame on the kernel stack, write
`%usp`, `reti`. The current Linux exit path builds a three-word shim below
the user stack and runs `reti` on it (`c33_restore`); the shim and the
`.Lbad_stack` check are not used in extended mode.

### 4.3 Vectors

| Vector | Use | Return PC |
| --- | --- | --- |
| 4 | Page fault (FSR, FAR) | Section 5.4 |
| 5 | Privilege violation (FSR.CAUSE = 8) | Faulting instruction |
| 1, 8-11 | Reserved | - |

All other vectors keep their PE meaning.

### 4.4 Debug mode

`brk`, the debug exception, `retd` and the save area at DBBR keep the PE
behaviour: PC and R0 are saved at DBBR + 8 and DBBR + 12, the handler
address is read from DBBR, and other exceptions stay pending until `retd`.
The extensions in extended mode are:

- While the core is in debug mode, translation is suspended: every access
  is physical, whatever MMUCR.E holds.
- Debug entry latches PSR.U and clears it, so the handler runs in
  supervisor mode and `%sp` is SSP. `retd` restores the latched U and the
  translation state.

### 4.5 Double fault

A double fault is terminal. The core stops executing and latches a
record that the ARM side reads through the fabric's control registers:

| Field | Contents |
| --- | --- |
| PC | The return PC the failed exception would have pushed |
| PSR | PSR before the failed entry |
| Vector | The exception being entered |
| Stage | 1 frame translation, 2 vector read, 3 handler fetch translation |
| Address | The failing frame, vector or handler address |

The register file, both stack pointers and memory are left as they were
before the failed entry. The core restarts only through reset. A recoverable double-fault
handler is outside this version of the specification.

## 5. Translation

### 5.1 Enable, table switch and instruction fetch

When MMUCR.E = 0 every address is physical. When MMUCR.E = 1 every
instruction fetch, load, store and exception-frame access is translated,
in both modes. Vector reads (TTBR) and debug-mode accesses are always
physical.

A write to MMUCR or PTBR discards every instruction fetched after it,
and the next instruction is fetched under the new state. That next
instruction is translated, so the code that enables translation must be
mapped at a virtual address equal to the physical address (an identity
mapping of that page), and code that switches PTBR must be mapped at the
same address in both tables (Linux kernel text, mapped global).

Instruction fetches ahead of execution (prefetch, the next-line buffer,
paired fetch) report a fault only when the faulting instruction reaches
execution. A prefetch past a taken branch, or past the end of the mapped
code, never raises an exception.

### 5.2 Page table format

The format is RISC-V Sv32, bit for bit. Two levels, 4 KiB pages, 1024
four-byte entries per table:

```
VA[31:22]  VPN[1], index into the root table (PTBR)
VA[21:12]  VPN[0], index into the second-level table
VA[11:0]   offset in the page
```

Page table entry:

```
31             20 19          10 9   8 7   6   5   4   3   2   1   0
+----------------+--------------+-----+---+---+---+---+---+---+---+---+
|     PPN[1]     |    PPN[0]    | RSW | D | A | G | U | X | W | R | V |
+----------------+--------------+-----+---+---+---+---+---+---+---+---+
```

| Field | Meaning |
| --- | --- |
| V | Valid. With V = 0 bits 31-1 are ignored by hardware (swap entries) |
| R, W, X | Read, write, execute permission |
| U | Accessible in user mode |
| G | Global: matches every ASID |
| A | Accessed |
| D | Dirty |
| RSW | Ignored by hardware, for the kernel |
| PPN | Physical page number; the physical address is PPN << 12 |

Sv32 defines a 34-bit physical address. The C33 bus is 32 bits, so
PPN[1] bits 11-10 (PTE bits 31-30) must be zero; otherwise the access
faults with CAUSE = 9. Software uses the standard Sv32 masks unchanged.

Entry rules:

- A valid entry with R = W = X = 0 is non-leaf: PPN is the physical page
  of the second-level table. In a non-leaf entry D, A and U must be zero
  (CAUSE = 3 otherwise). A non-leaf entry in the second level is reserved
  (CAUSE = 3).
- A valid root entry with any of R, W or X set is a 4 MiB megapage, and
  the entry's PPN[0] must be zero (CAUSE = 7 otherwise).
- W = 1 with R = 0 is reserved (CAUSE = 3).
- G = 1 in a non-leaf entry makes every translation below it global. A
  translation is global if G is set in the leaf or in the non-leaf entry
  above it.

A and D are not set by hardware (Sv32 with Svade behaviour). An access
through an entry with A = 0, or a store through an entry with D = 0,
raises a page fault with CAUSE = 5 or 6.

### 5.3 Permission checks

| Access | Required in user mode | Required in supervisor mode |
| --- | --- | --- |
| Fetch | V, X, U, A | V, X, A, and U = 0 |
| Load | V, R, U, A | V, R, A |
| Store | V, W, U, A, D | V, W, A, D |

Supervisor loads and stores may use user pages, with the range checks and
fault recovery of section 9.2. Supervisor fetches from user pages fault
(CAUSE = 4).

`bset`, `bclr` and `bnot` check as a store before the read. `btst` checks
as a load.

### 5.4 Precise page faults and the commit rule

An instruction changes architectural state (registers, either stack
pointer, PSR, memory) only after every translation it will use has
succeeded. The translations an instruction uses are the fetch of the
instruction, the fetch of any `ext` prefixes before it, the instruction's
data accesses, and for a delayed branch the fetch of the delay slot
instruction. A page fault
therefore leaves all state as it was before the instruction, and the saved
PC is the restart address:

| Faulting translation | Saved PC |
| --- | --- |
| Fetch of an instruction | That instruction |
| Fetch of an `ext` prefix or an extended instruction | The first `ext` of the sequence |
| Data access of an extended instruction | The first `ext` of the sequence |
| Data access of `call`, `call.d`, `ret`, `ret.d`, `int` | That instruction |
| Fetch of a delay slot instruction | The delayed branch; `call.d` has not pushed and `ret.d` has not popped |
| Post-increment loads `[%rb]+` | That instruction, `%rb` unchanged |
| `push`, `pop`, `pushn`, `popn`, `pushs`, `pops` | That instruction, `%sp` and all registers unchanged |

Delay slot instructions never access memory (PE manual 5.14.2), so a
delayed branch and the delay slot form one unit: the branch's own data access
and the slot's fetch are both translated before either commits.

`pushn` and `popn` move at most 16 words (64 bytes), which spans at most
two pages; the first and last addresses are translated before the first
access.

Interrupts remain masked between an `ext` and the extended instruction
and between a delayed branch and the delay slot (unchanged PE behaviour).

### 5.5 Fault registers

On a page fault or privilege violation, FAR holds the faulting virtual
address (the instruction address for fetch faults and privilege
violations) and FSR holds:

| Bits | Field | Values |
| --- | --- | --- |
| 3-0 | CAUSE | 1 root entry invalid, 2 second-level entry invalid, 3 permission or reserved encoding, 4 user/supervisor mismatch, 5 A clear, 6 D clear on store, 7 misaligned megapage, 8 privileged instruction, 9 physical address above 32 bits |
| 5-4 | ACCESS | 0 fetch, 1 load, 2 store, 3 read-modify-write |
| 6 | USER | 1 if the access was from user mode |

### 5.6 Updating an entry after a fault

A page fault does not change the TLB. Because an entry may be loaded at
any time while it is valid (section 5.7), a stale translation can be
loaded between the fault and the repair. The repair sequence is
therefore:

1. Update the entry (for example set A, or D for a store) with an
   ordinary store, under the page table lock.
2. Execute `tlbi.va` for the faulting address. This completes the store,
   abandons any older walk and removes any stale translation.
3. Return with `reti`; the restarted access walks the updated table.

Linux's generic fault path sets A and D through `ptep_set_access_flags()`
and then flushes the page from the local TLB in `update_mmu_cache()`.

### 5.7 ASIDs and TLB

PTBR bits 31-12 are the physical address of the root table and bits 7-0
the current ASID. Bits 11-8 read as zero. Writing PTBR does not invalidate
TLB entries.

Translations from non-global entries are tagged with the ASID that was
current when they were loaded. Global translations match in every address
space; the kernel's mappings are global.

The TLB is not architecturally visible: TLB size, associativity and
replacement are implementation choices, and an entry may be loaded at any
time while it is valid in the current tables. Software invalidates after
changing or removing a valid entry:

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `tlbi.va %rs` | `0x0300 \| rs` | Invalidate entries for the page that contains the address in `%rs`, every ASID, global included |
| `tlbi.asid %rs` | `0x0310 \| rs` | Invalidate non-global entries with ASID `%rs[7:0]` |
| `tlbi.all` | `0x0320` | Invalidate every entry |

An implementation may invalidate more entries than an instruction names,
up to the whole TLB. The first implementation makes all three a full
flush; ASID-selective and page-selective invalidation can follow without
an ISA change.

Each `tlbi`:

1. completes every earlier store to the point of coherence (the L2),
2. abandons any table walk in progress,
3. invalidates the entries named (or more),
4. discards every instruction fetched after it.

Later fetches and data accesses therefore walk the tables as they are
after the earlier stores. A `tlbi` is unnecessary when an invalid entry
becomes valid, because invalid entries are never loaded into the TLB.

### 5.8 Caches

Loads through two virtual mappings of one physical page return the same
data. Cache maintenance is independent of the virtual address. In the
default single-CPU KV260 Linux build, the 128 KiB instruction cache
has four ways and selects a set with physical address bits 14–4. The
128 KiB data cache is direct-mapped and uses bits 16–4. Both use
physical tags. Fills replace a line only in the requesting cache.

The [SMP build](SMP.md#memory-and-ordering) gives each CPU private,
direct-mapped caches with 32 KiB for instructions and 16 KiB for data.
In both builds, a store from a CPU or the ARM window updates matching
bytes in every resident copy, including the issuing CPU's caches.

The physical memory map determines which addresses are cached. Page
table entries don't carry cache attributes.

## 6. Special registers

Accessed with the existing `ld.w %rd,%sreg` (`0xA400 | sreg << 4 | rd`)
and `ld.w %sreg,%rs` (`0xA000 | rs << 4 | sreg`) forms. In PE mode all of
these are unimplemented (section 2.1).

| Number | Name | Reset | Access | Contents |
| --- | --- | --- | --- | --- |
| 4 | `%ptbr` | 0 | Supervisor | Root table physical address, ASID |
| 5 | `%far` | 0 | Supervisor, read only | Fault address |
| 6 | `%fsr` | 0 | Supervisor, read only | Fault status |
| 7 | `%mmucr` | 0 | Supervisor | Bit 0 E (translation on); other bits read as zero |
| 9 | `%tp` | 0 | User and supervisor | Thread pointer for the `c33-linux-gnu` ABI |
| 12 | `%cpuid` | implementation | Supervisor, read only | Core number in bits 15–0, feature bits in 31–16 |
| 13 | `%usp` | undefined | Supervisor | User stack pointer bank |
| 14 | `%ssp` | undefined | Supervisor | Supervisor stack pointer bank |

Binutils names 4-7 and 9 `%lco`, `%lsa`, `%lea`, `%sor` and `%dp` after
the ADV core registers. The new names are assembled when the target is the
extended core.

## 7. `fence`

Encoding `0x0330`. Completes every earlier load and store to the point of
coherence (the L2) before any later access and discards fetched but
unexecuted instructions. Stores update the instruction cache but don't
replace instructions already in the fetch queue. Execute a `fence` after
writing code and before running it. Also use one before releasing a lock
and between a page table store and a dependent access if a `tlbi` won't
intervene.

## 8. Extended integer instructions

### 8.1 `ll.w` and `sc.w`

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `ll.w %rd,[%rb]` | `0xAF00 \| rb << 4 \| rd` | Load word, set a reservation on the word's 16-byte line |
| `sc.w %rs,[%rb]` | `0x0500 \| rb << 4 \| rs` | If the reservation is held on that line, store `%rs` and set PSR.Z = 1; otherwise leave memory unchanged and set PSR.Z = 0. Clears the reservation either way. N, V and C are unchanged. |

Exception entry, `reti` and `sc.w` clear the reservation. In the SMP
build, a write to the same physical line from another CPU or the ARM
window also clears it. The issuing CPU's ordinary stores preserve it. An `ext`
before either instruction raises the undefined instruction exception.
Both are translated, checked as a load (`ll.w`) or a store (`sc.w`), and
fault precisely. Both require word alignment.

Compare-and-swap:

```
1:  ll.w  %r4,[%r6]
    cmp   %r4,%r7
    jrne  2f
    ld.w  %r5,%r8
    sc.w  %r5,[%r6]
    jrne  1b
2:
```

#### `ll.d` and `sc.d`

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `ll.d %rd,[%rb]` | `0xEE00 \| rb << 4 \| rd` | Load eight bytes into `%rd` and `%rd+1`, set a reservation on the 16-byte line |
| `sc.d %rs,[%rb]` | `0xEF00 \| rb << 4 \| rs` | If the reservation is held on that line, store `%rs` and `%rs+1` and set PSR.Z = 1; otherwise leave memory unchanged and set PSR.Z = 0. Clears the reservation either way. N, V and C are unchanged. |

The data register is even and holds the low word. An odd number and a
prefix are undefined. The base can be any register, including one of the
two that `ll.d` writes. Both instructions require 8-byte alignment. They
are part of every extended core and have no feature bit.

There is one reservation, and the rules of `ll.w` and `sc.w` apply to it
without regard to the size of the access that set it.

In cached memory both accesses are atomic: `ll.d` returns eight bytes
that were in memory at one time, and other CPUs see all eight bytes of an
`sc.d` at once. An `ll.d` by itself is therefore an atomic 64-bit load. A
64-bit store takes the loop:

```
1:  ll.d  %r4,[%r6]
    sc.d  %r8,[%r6]
    jrne  1b
```

Outside cached memory, and for the ARM side on a machine with one CPU,
either instruction can appear as two word accesses, the low word first.

### 8.2 Byte alignment

#### Halfwords and words at any address

In extended mode `ld.h`, `ld.uh` and `ld.w` load and store at any byte
address in RAM. The register, displacement, `%sp` and postincrement forms
are all included. With an `ext` prefix, the displacement of the `%sp` form
is in bytes and can have any value.

| Access | Behaviour |
| --- | --- |
| Inside a 16-byte line | One access. An address that is not a multiple of the size takes no extra clock |
| Across two lines | A load reads both lines. A store is split into two or three aligned bytes and halfwords, in address order, so another CPU can see a part of the store |
| Across two pages | Both pages are translated and checked before a register or a byte of memory changes |
| Page fault on the second page | Vector 4. FAR holds the first byte of that page. The saved PC is the restart address of section 5.4 |
| Unaligned, outside RAM (I/O, internal RAM) | Vector 6, after the translation of each page. A page fault has priority |

RAM is the set of 256 MiB physical regions in the `LINE_STORE_BANKS`
parameter of the core, and `NO_RAM_BANKS` in wremu-kv260 is the complement.

Vector 6 is still raised before the translation for a misaligned `ll.w`,
`sc.w`, `ll.d`, `sc.d`, `fill.w`, `copy.w` or `copy565.w` and for the
destination of `copyu.w`. In PE mode every misaligned halfword or word
raises vector 6.

#### `align1`, `align2` and `align3`

Bit 16 of `%cpuid` advertises `align1`, `align2` and `align3`. The
original core reads zero. Linux sets bit 0 of `AT_HWCAP`
(`HWCAP_C33_ALIGN`).

The two registers hold consecutive little-endian words, with the lower
address in `%rd`. The result consists of the four bytes starting at
offset 1, 2 or 3 in that eight-byte sequence.

| Instruction | Encoding | New value of `%rd` |
| --- | --- | --- |
| `align1 %rd,%rs` | `0x0400 \| rs << 4 \| rd` | `(rd >> 8) \| (rs << 24)` |
| `align2 %rd,%rs` | `0x0600 \| rs << 4 \| rd` | `(rd >> 16) \| (rs << 16)` |
| `align3 %rd,%rs` | `0x0700 \| rs << 4 \| rd` | `(rd >> 24) \| (rs << 8)` |

The source register number must be odd. Even sources can select other
instructions, including `divremu.w`. Both operands are read before the
write, so using the same register twice rotates it right by 8, 16 or
24 bits. The shifts are logical and the result is 32 bits. The
instructions preserve PSR and the load reservation. An `ext` prefix
raises the undefined instruction exception.

### 8.3 Repeated word store

Bit 17 of `%cpuid` advertises `fill.w`. Linux exposes this feature as
bit 1 of `AT_HWCAP` (`HWCAP_C33_FILL`).

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `fill.w [%rb]+,%rs` | `0xbf00 \| rb << 4 \| rs` | Store the old value of `%rs` at offsets 0, 4, 8 and 12 from the old `%rb`, then add 16 to `%rb` |

The base must be `%r6` or `%r7`. Any general register can supply the
word, including the base itself. PSR and the reservation are preserved.
An `ext` prefix raises the undefined instruction exception. The address
must be 16-byte aligned or the core raises vector 6. The entire line fits
in one page. A failed store translation or permission check raises vector
4 with the base address in FAR, before any write or base update.

The KV260 L1 can accept all four words as a single store in the external
RAM region. Internal RAM and peripherals receive four word stores in
address order. Other machines can select the wide interface for each
256 MiB physical region with `LINE_STORE_BANKS`. It defaults to ordinary
word stores everywhere. Software can't assume 16-byte atomicity.

### 8.4 Aligned line copy

Bit 18 of `%cpuid` advertises `copy.w`. Linux exposes it as bit 2 of
`AT_HWCAP` (`HWCAP_C33_COPY`).

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `copy.w [%rb]+,%rd` | `0xbf00 \| rb << 4 \| rd` | Copy 16 bytes from the old `%rb` to the old `%rb + %rd`, then add 16 to `%rb` |

The source base is `%r10` or `%r11`. Any general register can hold the
destination displacement, including the base itself. For a forward copy
loop, subtract the source from the destination once and keep the
difference in `%rd`. Addition wraps modulo 2³². The instruction preserves
PSR and the reservation. An `ext` prefix raises the undefined instruction
exception.

Both addresses must be 16-byte aligned. Misalignment raises vector 6
before translation. A source load fault takes precedence over a
destination store fault. Either raises vector 4 with the failing address
in FAR and the corresponding access type in FSR. The destination and
base are unchanged so execution can restart after resolving the fault.

Use ordinary memory for both operands. Each line fits in a page.
The KV260 L1 saves a whole source line and can accept the destination
request as the read completes. Word accesses, including page walks,
leave that line intact. If either physical region lacks line support,
the core copies in ascending word order. The transfer isn't atomic.

### 8.5 Line copy from an unaligned source

Bit 19 of `%cpuid` advertises `copyu.w`. Linux exposes it as bit 3 of
`AT_HWCAP` (`HWCAP_C33_COPYU`).

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `copyu.w [%rb]+,%rd` | `0x0300 \| rb << 4 \| rd` | Copy 16 bytes from the old `%rb` to the old `%rb + %rd`, then add 16 to `%rb` |

The register choices, wraparound, PSR, reservation and prefix rules
match `copy.w`. The source can have any byte offset. The destination
must still be 16-byte aligned. Check alignment before translation,
then check the first source byte, the last source byte if the read
spans two lines, and finally the destination. A fault reports the
address checked in FAR, including `%rb + 15` on a second-page load
fault. Neither the destination nor the base changes on a fault.

Use ordinary RAM. Overlapping ranges give the same result as reading
all 16 bytes before writing. The transfer isn't atomic. The KV260 L1
saves the two source lines independently, so the pages can occupy
unrelated frames. If any part lacks line support, the core checks
both source fragments and probes the destination before copying
individual bytes in the direction that preserves the source.

For consecutive `copyu.w` instructions using the same postincrement
register, the KV260 can keep the unused bytes of the last source
line. The next read supplies the remaining bytes. A paired subtract
of 32 changes the source stride from +16 to −16. The L1 keeps the
unused bytes of both source lines, so a copy can change direction.
Reuse requires a wide port, a source within one page and a previous
store that couldn't have changed the saved line. A matching page
offset blocks reuse even through a different virtual mapping. A stall
on the data port or an intervening ARM window access restores the
ordinary read sequence.

### 8.6 Packed pixels

Bit 20 of `%cpuid` advertises both pixel instructions. Linux exposes
them as bit 4 of `AT_HWCAP` (`HWCAP_C33_PIXEL`).

| Instruction | Encoding | Allowed sources |
| --- | --- | --- |
| `blend565 %rd,%rs` | `0x0300 \| rs << 4 \| rd` | `%r8`, `%r9` |
| `addsat.b %rd,%rs` | `0x0300 \| rs << 4 \| rd` | `%r13`, `%r15` |

Both read the old values of the operands, including when the registers
coincide. Only the destination GPR changes. They leave PSR, ALR, AHR
and the load-linked reservation alone. They work in either privilege
mode. An `ext` prefix makes them undefined.

`addsat.b` adds corresponding unsigned bytes of the source and
destination, clamping each sum to 255 independently.

`blend565` composites an opaque pen through two 8-bit coverage masks.
The low byte of the source applies to the low halfword of the
destination and the next byte to the high halfword. The high half of
the source is ignored. ALR holds the pen as `0xXXRRGGBB`. Each background
halfword holds RGB565, with red in bits 15–11. Expand each background
component to eight bits by repeating its most significant bits. For
each component of each pixel, calculate

```
scale(c, a) = floor((c * a + 127) / 255)
out = scale(pen, coverage) + scale(background, 255 - coverage)
```

Keep the high 5, 6 and 5 bits of the resulting components. The two
roundings match Pixman's 8-bit OVER. For BGR565 swap red and blue in
the pen. An ordinary multiply overwrites ALR, so load the pen after
any address calculations that might use a multiply.

### 8.7 Unsigned division

Bit 21 of `%cpuid` advertises `divremu.w`. Linux exposes it as bit 5 of
`AT_HWCAP` (`HWCAP_C33_DIVREM`).

| Instruction | Encoding | Allowed divisors |
| --- | --- | --- |
| `divremu.w %rd,%rs` | `0x0700 \| rs << 4 \| rd` | `%r12`, `%r14` |

Divide the old unsigned 32-bit value of `%rd` by the old unsigned
32-bit value of `%rs`. Write the quotient to `%rd` and the remainder
to ALR. A zero divisor gives quotient zero and the original dividend
as the remainder, matching the C33 libgcc helpers. Both operands are
read before either write, including when the registers coincide.
PSR, AHR and the load-linked reservation are preserved.

The instruction works in both privilege modes. An `ext` prefix makes
it undefined. It can occupy a delay slot. Read ALR before executing a
multiply or another divide if the remainder is needed.

### 8.8 Single-precision arithmetic

Bit 22 of `%cpuid` advertises the six binary32 instructions together.
Linux exposes them as bit 6 of `AT_HWCAP` (`HWCAP_C33_BINARY32`).

| Instruction | Encoding | New value of `%rd` |
| --- | --- | --- |
| `fadd.s %rd,%rs` | `0x0000 \| rs << 4 \| rd` | `rd + rs` |
| `fsub.s %rd,%rs` | `0x0100 \| rs << 4 \| rd` | `rd - rs` |
| `fmul.s %rd,%rs` | `0x0200 \| rs << 4 \| rd` | `rd * rs` |
| `fdiv.s %rd,%rs` | `0x0300 \| rs << 4 \| rd` | `rd / rs` |
| `itof.s %rd` | `0x0120 \| rd` | Signed 32-bit integer to binary32 |
| `ftoi.s %rd` | `0x0130 \| rd` | Binary32 to signed 32-bit integer |

Any general register can be the destination. The second operand is
`%r6` or `%r7`. Both operands are read before writeback, even if the
registers coincide. The instructions work in both privilege modes
and in delay slots. They preserve PSR, AHR, ALR and the load-linked
reservation. A prefix makes them undefined. The operands and result
use ordinary general registers, so context switches and signal frames
don't need extra state.

Arithmetic and integer-to-float conversion round to nearest with ties
to even, including subnormal results. Overflow gives signed infinity.
The first signaling NaN wins, otherwise the first quiet NaN wins.
The result keeps its sign and payload with the quiet bit set. Subtraction
doesn't negate a NaN. Other invalid operations, including zero divided
by zero and infinity multiplied by zero, produce the quiet NaN
`0x7fc00000`.
`ftoi.s` truncates toward zero. Results outside the signed range,
infinities and NaNs saturate to `INT32_MIN` or `INT32_MAX` according
to the input sign bit. These rules match the C33 libgcc helpers.
The instructions don't generate floating-point traps or status flags.

### 8.9 Packing RGB565 pixels

Bit 23 of `%cpuid` advertises `pack565`. Linux exposes it as bit 7
of `AT_HWCAP` (`HWCAP_C33_PACK565`).

`pack565 %rd,%rs` encodes as `0x0100 | rs << 4 | rd`. Any general
register can be the destination. The source is `%r10` or `%r11`.
The instruction reads both registers before updating the destination.
For each input it concatenates bits 23–19, 15–10 and 7–3, discarding
the high byte and truncating each channel. The old destination supplies
the low halfword and the source supplies the high halfword. A word
store puts the two pixels in that order in memory. Aliasing the two
operands duplicates one color.

The instruction runs in either privilege mode and can occupy a delay
slot. It preserves PSR, AHR, ALR and the load-linked reservation. An
`ext` prefix raises the undefined instruction exception.

### 8.10 CRC-32 over one word

Bit 24 of `%cpuid` advertises `crc32.w`. Linux exposes it as bit 8
of `AT_HWCAP` (`HWCAP_C33_CRC32`).

`crc32.w %rd,%rs` encodes as `0x0100 | rs << 4 | rd`. The source is
`%r14` or `%r15`. Any general register can hold the running CRC.
The operation reads both operands before writing the destination and
consumes the source one byte at a time, least significant byte first.
It uses the reflected IEEE polynomial, as in gzip.

```c
uint32_t crc = rd ^ rs;
for (int i = 0; i < 32; i++)
    crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
rd = crc;
```

For gzip, start with all ones and complement the final CRC once.
For example, feeding words `0x34333231` and `0x38373635` ("12345678")
leaves `0x651f2550` in the destination, giving checksum `0x9ae0daaf`.
Aliased operands give zero. The instruction runs in either privilege
mode, can occupy a delay slot and preserves PSR, AHR, ALR and the
reservation. An `ext` prefix raises the undefined instruction exception.

### 8.11 Copying eight pixels to RGB565

Bit 25 of `%cpuid` advertises `copy565.w`. Linux exposes it as bit 9
of `AT_HWCAP` (`HWCAP_C33_COPY565`).

| Instruction | Encoding | Operation |
| --- | --- | --- |
| `copy565.w [%rb]+,%rd` | `0x0200 \| rb << 4 \| rd` | Read eight 32-bit colors at the old `%rb`, store eight 16-bit colors at the old `%rb + %rd`, then add 32 to `%rb` |

The base is `%r10` or `%r11`. Any general register can hold the byte
displacement, including the base itself. Addition wraps modulo 2³².
For each input word, bits 23–19, 15–10 and 7–3 become bits 15–11,
10–5 and 4–0 of the corresponding output halfword. This matches
`pack565` for four pairs in memory order. Alpha doesn't affect the
result. Matching BGR layouts work the same way.

Both addresses must be 16-byte aligned. The first input line can be
the last line of a page. Check alignment first (vector 6), then load
access at `%rb` and `%rb + 16` in that order, then store access at
`%rb + %rd`. Each fault reports the failing address and leaves both
the base and destination unchanged. Use ordinary RAM. All eight reads
precede the first write, even for overlapping physical ranges. The
transfer isn't atomic.

The instruction works in either mode and in a delay slot. It preserves
PSR, AHR, ALR and the reservation. An `ext` prefix raises the undefined
instruction exception. For consecutive groups, subtract 16 from the
displacement after each instruction. The source advances by 32 bytes
while the next output starts 16 bytes after the last one.

### 8.12 Counting zero bits

Bit 26 of `%cpuid` advertises both instructions. Linux reports bit 10
of `AT_HWCAP` (`HWCAP_C33_ZCOUNT`). Core zero with all eleven optional
features reads `0x07ff0000`.

| Instruction | Encoding | Effect |
| --- | --- | --- |
| `clz.w %rd` | `0x02e0 \| rd` | Replace the word with its count of leading zero bits |
| `ctz.w %rd` | `0x02f0 \| rd` | Replace the word with its count of trailing zero bits |

All sixteen registers are encodable. Either operation on zero returns
32. Both work in user and supervisor modes and can occupy a delay slot.
They preserve PSR, AHR, ALR and the reservation. An `ext` prefix raises
the undefined instruction exception.

### 8.13 Double-precision arithmetic, comparisons and conversions

These instructions are part of every extended core and have no feature
bit. They occupy `0xe000`–`0xedff`: bits 11–8 select the operation, bits
7–4 `%rs` and bits 3–0 `%rd`.

| Instruction | Encoding | Effect | Clocks |
| --- | --- | --- | ---: |
| `fadd.d %rd,%rs` | `0xe000 \| rs << 4 \| rd` | `rd + rs` | 10 |
| `fsub.d %rd,%rs` | `0xe100 \| rs << 4 \| rd` | `rd - rs` | 10 |
| `fmul.d %rd,%rs` | `0xe200 \| rs << 4 \| rd` | `rd * rs` | 12 |
| `fdiv.d %rd,%rs` | `0xe300 \| rs << 4 \| rd` | `rd / rs` | 35 |
| `fcmp.d %rd,%rs` | `0xe400 \| rs << 4 \| rd` | Compare binary64, set PSR | 5 |
| `fcmp.s %rd,%rs` | `0xe500 \| rs << 4 \| rd` | Compare binary32, set PSR | 5 |
| `itof.d %rd,%rs` | `0xe800 \| rs << 4 \| rd` | Signed 32-bit integer to binary64 | 8 |
| `utof.d %rd,%rs` | `0xe900 \| rs << 4 \| rd` | Unsigned 32-bit integer to binary64 | 8 |
| `ftoi.d %rd,%rs` | `0xea00 \| rs << 4 \| rd` | Binary64 to signed 32-bit integer | 6 |
| `ftou.d %rd,%rs` | `0xeb00 \| rs << 4 \| rd` | Binary64 to unsigned 32-bit integer | 6 |
| `fcvt.d.s %rd,%rs` | `0xec00 \| rs << 4 \| rd` | Binary32 to binary64 | 6 |
| `fcvt.s.d %rd,%rs` | `0xed00 \| rs << 4 \| rd` | Binary64 to binary32 | 6 |

The clocks are for normal operands and results in the KV260 core.
Subnormals and sums that cancel take longer.

A binary64 operand is an even register and the one after it, with the
low word in the even register. An odd register number for a binary64
operand is undefined. Integers and binary32 values can use any general
register. Every operand is read before the first write, so operands can
overlap.

The rounding, NaN and invalid-operation rules are those of section 8.8,
with `0x7ff8000000000000` as the result of an invalid operation.
Conversions to integers truncate toward zero. `ftoi.d` saturates like
`ftoi.s`. `ftou.d` gives 0 for every input with the sign bit set and
`0xffffffff` for other inputs that are too large, including NaNs.
Conversions between the formats quiet a NaN and keep the sign and the
leading payload bits.

A comparison writes only the PSR flags:

| Outcome | C | V | Z | N |
| --- | ---: | ---: | ---: | ---: |
| `rd < rs` | 1 | 0 | 0 | 1 |
| `rd = rs` | 0 | 0 | 1 | 0 |
| `rd > rs` | 0 | 0 | 0 | 0 |
| Unordered | 1 | 0 | 0 | 0 |

`jreq`, `jrlt`, `jrle`, `jrugt` and `jruge` test the ordered relations
and are not taken for an unordered result. `jrne`, `jrult`, `jrule`,
`jrgt` and `jrge` are their complements or include the unordered case.
Both signs of zero compare equal.

The other instructions preserve PSR. All of them preserve AHR, ALR and
the load-linked reservation, work in both privilege modes and can occupy
a delay slot. A prefix makes them undefined.

## 9. Software

### 9.1 Linux configuration

The C33 architecture supports kernels with and without an MMU. The
[SMP option](SMP.md) requires the MMU.

- The MMU kernel uses Sv32 page tables and software A/D handling
  (section 5.6). It uses ASID zero and flushes the TLB on each change
  of address space. SMP also invalidates stale translations on remote
  CPUs running the same address space.
- The linear map at `PAGE_OFFSET = 0x80000000` maps up to 1,792 MiB of
  DDR starting at physical `0x10000000`. It ends at `VMALLOC_START`
  (`0xf0000000`). The KV260 MMU configuration enables `CONFIG_HIGHMEM`
  so Linux can allocate the rest to user pages and the page cache.
  The physical split falls at `0x80000000`. Kernel allocations and
  page tables stay in low memory.
- Above vmalloc, two shared Sv32 tables cover permanent highmem mappings
  at `0xfe000000` and local mappings below the boot tree at `0xfe800000`.
  Local unmap invalidates the slot's TLB entry. The caches use physical
  addresses, so aliases don't need a cache flush. Reads and writes through
  `/dev/mem` map the current RAM page temporarily, including high pages.
- user space 0x00000000-0x7fffffff, page 0 unmapped
- exception entry on SSP with the user SP read from `%usp`, replacing the
  stack checks and return shim in `irq-entry.S`
- `binfmt_elf_fdpic` for the existing user space, and plain ELF for the C33
  Linux ELF ABI (`c33mmu-linux-musl`, `host-tools/toolchain-c33/gcc/ABI.md`)

### 9.2 Kernel requirements

Each of these replaces behaviour the no-MMU port has today:

- **U from kernel state only.** Every return to user space builds PSR.U = 1,
  IE = 1 and IL = 0 in the kernel. `start_thread()` sets U. Signal return
  and ptrace copy only N, Z, V and C from user-controlled data;
  `c33_user_psr()` forces U = 1, IE = 1 and IL = 0.
- **`TASK_SIZE = 0x80000000`** (today `0xffffffff`). `access_ok(ptr, size)`
  is `size <= TASK_SIZE && ptr <= TASK_SIZE - size`, which avoids
  overflow.
- **User mappings are U = 1.** Below `TASK_SIZE` the kernel maps only
  pages with U = 1, so a supervisor access to a checked user address uses
  the same R and W permissions as a user access. This is the basis of
  the permission check in section 9.4.
- **Fault-recovering user access.** `copy_to_user`, `copy_from_user`,
  `get_user`, `put_user`, `strncpy_from_user`, `clear_user` and the futex
  atomics use exception-table fixups. A supervisor page fault at a user
  address is first handled by the normal fault path, which populates an
  untouched anonymous page, breaks copy-on-write, or reads a file page,
  and may sleep; the access is then retried. The fixup is taken only when
  the fault cannot be resolved (no mapping, or a permission the mapping
  does not grant) or the context cannot sleep (`pagefault_disable()`,
  atomic context). The fixup returns `-EFAULT` or the count not copied,
  and partial copies are reported exactly. The raw `memcpy` user copies
  are removed.
- **Legacy TLS page** (section 9.3) and **legacy atomic emulation**
  (section 9.4).

Required tests: signal return with a forged PSR (U = 0, IE = 0) stays in
user mode with interrupts on; ptrace writing PSR likewise; a `read()` into
a fresh anonymous mapping that the program has not touched; a `read()`
after `fork()` whose buffer is a copy-on-write page, so the first write to
the page comes from the system call; a `read()` and a `write()` whose
buffer runs from a mapped page into an unmapped page return a partial
count; a futex call on an unmapped address returns `-EFAULT`.

### 9.3 Legacy thread pointer

Existing C33 Linux binaries read the thread pointer from the fixed address
`0x00001fbc` (GCC `c33-linux-tls.h`, LLVM `C33ISelLowering.cpp`, kernel
`asm/tls.h`). On the no-MMU port that word is in A0 RAM, in a page shared
with other on-chip data.

For an FDPIC process the MMU kernel maps a dedicated read-only user page at
virtual address `0x1000`, one page per address space. The page is zero
except for offset `0xfbc`, which holds the pointer of the thread running
in that address space. The kernel writes the word through the direct map:

- on every switch to a task in that address space;
- in `c33_set_tls` before the system call returns, so the calling thread
  reads the new pointer without a context switch (the no-MMU syscall in
  `kernel/process.c` writes the A0 word the same way);
- on exec, where the new address space starts with zero.

User addresses `0x1000-0x1fff` are reserved in those processes. The
physical A0 page is never mapped to user space.

One page serves every task in an address space only if those tasks never
run at the same time. In the multicore design, every task that shares an
FDPIC address space runs on one core (forced affinity): threads, and also
tasks from `CLONE_VM` without `CLONE_THREAD`, `vfork()` included. Binaries
for the `c33-linux-gnu` ABI use `%tp` and run on any core.

Required test: `c33_set_tls` followed immediately by a load from `0x1fbc`
in the same thread returns the new pointer.

### 9.4 Legacy atomics

Existing binaries implement compare-and-swap and exchange by masking
interrupts around a load and a store. GCC (`c33.md`, `c33_cas` and
`c33_xchg`) and LLVM (`C33AsmPrinter.cpp`) emit the same two sequences:

```
compare-and-swap                exchange
ld.w   %rS,%psr                 ld.w   %rS,%psr
psrclr 4                        psrclr 4
LD     %rD,[%rA]                LD     %rD,[%rA]
cmp    %rD,%rE                  ST     [%rA],%rN
jrne   L                        ld.w   %psr,%rS
ST     [%rA],%rN
L: ld.w %psr,%rS
```

LD is `ld.ub`, `ld.uh` or `ld.w`, and ST the store of the same size.

LLVM and the libatomic of GCC access 8 bytes at an 8-byte boundary with
two word accesses in one masked sequence. The atomic load, exchange and
compare-and-swap are:

```
load                  exchange              compare-and-swap
ld.w   %rS,%psr       ld.w   %rS,%psr       ld.w   %rS,%psr
psrclr 4              psrclr 4              psrclr 4
ld.w   %rD,[%rA]      ld.w   %rD,[%rA]      ld.w   %rD,[%rA]
ext    4              ext    4              ext    4
ld.w   %rH,[%rA]      ld.w   %rH,[%rA]      ld.w   %rH,[%rA]
ld.w   %psr,%rS       ld.w   [%rA],%rN      cmp    %rD,%rE
                      ext    4              jrne   L
                      ld.w   [%rA],%rM      cmp    %rH,%rF
                      ld.w   %psr,%rS       jrne   L
                                            ld.w   [%rA],%rN
                                            ext    4
                                            ld.w   [%rA],%rM
                                            L: ld.w %psr,%rS
```

In extended mode `psrclr 4` from user mode raises vector 5. The kernel
reads the instructions that follow and, if they match one of these
sequences exactly (registers consistent, `jrne` targeting the final
instruction), performs the operation on behalf of the program. Let `A` be
`%rA`, `n` the access size (1, 2 or 4 bytes), `W = A & ~3` the containing
word, `shift = (A & 3) * 8` (little-endian) and `mask = (1 << 8n) - 1`.

1. **Alignment.** If `A` is not a multiple of `n`, the original LD of PE
   mode raises the address misaligned exception (vector 6). The emulation
   delivers the signal the kernel sends for vector 6, under the signal rule
   below.
2. **Address check.** `access_ok(W, 4)` must hold; otherwise the
   emulation delivers `SIGSEGV` under the signal rule. `W` is aligned, so
   `A` to `A + n - 1` lies in the same word and the same page. Below
   `TASK_SIZE` the MMU kernel maps only U = 1 pages (section 9.2), and
   supervisor loads and stores check the same R, W, A and D bits as user
   ones (section 5.3), so after this check the emulated `ll.w` succeeds
   exactly when the original LD would, and the emulated `sc.w` exactly
   when the original ST would. `sc.w` is executed only when the original
   ST would execute.
3. **Attempt**, with page faults disabled, using `ll.w`/`sc.w` on every
   configuration, one core included:
   1. `fence`
   2. `ll.w w,[W]`; `old = (w >> shift) & mask`
   3. Compare-and-swap only: if `old != %rE` (the full 32-bit register,
      which matches `cmp %rD,%rE` against the zero-extended load), go to
      step 6 without storing.
   4. `new = (w & ~(mask << shift)) | ((%rN & mask) << shift)`, which
      leaves the neighbouring bytes of `W` unchanged
   5. `sc.w new,[W]`; if it fails (Z = 0) because the reservation was
      lost, to an interrupt or to a store by another core to the same
      line, neighbouring bytes included, go back to step 2.
   6. `fence`
4. **Faults.** A fault inside the attempt leaves the attempt with the
   user word unchanged. The kernel then resolves the fault through the
   normal fault path (which may sleep) and repeats the whole operation
   from step 3. An unresolvable fault delivers the signal the original
   instruction would have raised (`SIGSEGV` with `SEGV_MAPERR` or
   `SEGV_ACCERR`, `si_addr` = `A`) under the signal rule. A failed compare
   never writes, so a read-only page faults only when the original ST
   would execute.
5. **Results.** `%rD = old` (zero-extended, as `ld.ub`, `ld.uh` and `ld.w`
   load it). N, Z, V and C are copied from `%rS` into PSR (the final
   `ld.w %psr,%rS` restores them) and U = 1, IE = 1, IL = 0 as in section
   9.2. The PC resumes after the final instruction.

The 8-byte sequences are performed in the same way with `ll.d` and `sc.d`
on the 8 bytes at `A`, which must be a multiple of 8. The load is one
`ll.d`.

**Signal rule.** Every signal raised by an emulated operation (misaligned
address, failed address check, unresolvable fault on the load or on the
store) reports the start of the sequence: the saved PC is the `psrclr 4`,
every register and PSR flag is as it was when the `psrclr 4` trapped,
and the failed attempt does not commit a store. Other cores may change memory
in the meantime. `%rS` already holds the PSR saved by the preceding
`ld.w %rS,%psr`, and `%rD` and the flags are not yet changed. Only
`si_addr` and `si_code` identify the failing access. If the handler
repairs the mapping and returns, the `psrclr 4` traps again and the whole
operation is emulated again, atomically.

This rule is the one visible difference from the original sequence on
an MMU: the original reports the LD or ST with `%rD` loaded and, for a
store fault after a matching compare, the flags set by `cmp`, but a
return to that ST would store without the atomic retry.

Every emulated operation is sequentially consistent (the two fences),
which covers the `__ATOMIC_SEQ_CST` operations that musl requests. The
result is exact on any number of cores, user code never runs with
interrupts masked, and each emulated operation costs a trap.

Required tests: byte, halfword, word and doubleword compare-and-swap and exchange,
successful and failed, against the original instruction sequence on a PE;
a misaligned halfword; an operation whose first access faults on an
untouched page and on a copy-on-write page; a matching compare-and-swap
on a read-only page whose `SIGSEGV` handler checks the reported state
(PC at the `psrclr 4`, `%rD` and the flags unchanged), makes the page
writable and returns, after which the operation completes atomically; a
non-matching compare-and-swap on a read-only page, which completes without
a signal; an address at or above `TASK_SIZE`; and a contention test
across cores. Threads of one FDPIC process all run on one core (section
9.3), so the contention test uses separate processes: two FDPIC
processes, pinned with `sched_setaffinity()` to different cores, update
adjacent bytes of one word in a `MAP_SHARED` mapping with emulated byte
operations, while a third FDPIC process on a third core checks, through
an emulated atomic flag in the same mapping, that every published update
is visible.

A `psrclr 4` that does not begin one of these sequences raises `SIGILL`.
The Go runtime (`go/gc/files/src/internal/runtime/atomic/atomic_c33.s`)
masks interrupts around longer operations, so existing Go binaries are
rebuilt for the extended core and run with `ll.w`/`sc.w`.

### 9.5 Toolchains

binutils gains the new mnemonics and register names under a separate
architecture variant, and assembling them for a PE is an error. For the
extended core, the compilers use `ll.w`/`sc.w` and `ll.d`/`sc.d` for atomics, and the C33
Linux ELF ABI uses `%tp` for the thread pointer. `linux/toolchain-mmu.sh`
builds that ABI's GCC, binutils and musl as `c33mmu-linux-musl`
(`host-tools/toolchain-c33/gcc/ABI.md`), and `linux/llvm-toolchain.sh` with
`C33_LINUX_TARGET=c33mmu-linux-musl` builds its LLVM toolchain
(`host-tools/toolchain-c33/llvm/README.md`). Both compilers load and store
an unaligned halfword or word in one instruction, and the kernel selects
`HAVE_EFFICIENT_UNALIGNED_ACCESS`.

## 10. Implementation notes (not architectural)

- The L1 is physically indexed. The translation unit in `rtl/c33_mmu.sv`
  compares one tag in the address stage. The fetch micro-TLB holds
  16 entries filled by VA bits 15–12. The core starts a branch lookup
  before the target addition finishes. It predicts the current page for
  a short branch and adds a page-rounded displacement for a longer one.
  The MMU checks the tag and permissions against the actual target. On
  a miss, the retry uses bits 15–12 of the complete target.
  Loads and stores have separate
  banks of 64 entries each. Read-modify-write operations use the store
  bank. This keeps a copy's source and destination hot even when they
  have the same index.
- The core predicts a data slot when it enters each memory step and
  holds that slot across stalls, before the address addition finishes.
  It XORs hints for the base and displacement, using SP for uncommon
  bases. For the Linux direct map (`0x80000000` through `0xefffffff`),
  the hint combines bits 27–22 with bits 30–28 so a 4 MiB leaf can
  share one translation. For 4 KiB pages the hint XORs address bits
  17–12, bits 23–18 rotated left by two, bits 29–24 and a final
  group of bit 30 followed by five copies of bit 31. The top 32 MiB
  of user space, where Linux places the stack, gets slots 60–63
  by bits 13–12. Other bases fold those slots onto 28–31. These
  slot assignments apply before the displacement is folded in.
  For the displacement, bits 17–12 are XORed with six copies of
  the sign bit, so offsets from −4096 through 4095 leave the base
  hint unchanged. The offset logic doesn't decode the mapping size.
  A carry or a change to SP can give two accesses to one page
  different hints. The MMU always compares the full page tag and checks
  permissions against the actual address.
- A micro-TLB miss latches the virtual page number. Fetch and data
  both look in the shared TLB on the next cycle. A shared hit fills
  the micro-TLB at that edge, so a data request can proceed two
  cycles after the initial miss. A shared miss can start a walk
  unless a PTBR write, MMUCR write or flush cancels the lookup.
- Both ports read the same two banks of distributed RAM. The KV260
  has 64 entries per bank. The 4 KiB bank indexes by the XOR of
  the two low six-bit groups of the virtual page number. The 4 MiB
  bank indexes by VA bits 27–22. Each entry carries the remaining
  tag, ASID, physical page number and permissions. Only the valid
  bits need a parallel clear. The standalone core simulation uses
  32 entries per bank and five-bit indices.
- A megapage occupies one shared slot. It may populate several
  micro-TLB slots, each of which takes the low ten physical page bits
  from the current virtual address. A hit in a micro-TLB remains valid
  after replacement in the shared bank. A PTBR or MMUCR write clears
  all micro-TLBs. A `tlbi` also clears the shared banks.
- The walker follows a table pointer immediately and registers the
  final PTE before checking it. It fills the requesting micro-TLB at
  the same time as the shared entry. The directed test in
  `rtl/mmu_tlb_test.sv` counts physical table reads through collisions
  in both banks, an ASID change and a flush. It runs at both sizes
  and also checks cancellation as a miss reaches the shared TLB.
- A multiple stack transfer probes the last
  word's page. Only FAR needs the first address the transfer reaches on
  that page. The transfer spans at most 64 bytes, so bit 12 distinguishes
  the pages even when the address wraps at 4 GiB.
- A walk reads two page table entries, or one for a megapage. The
  walker shares the CPU's physical data port, so a page table read
  can hit in the data cache. It follows the same ordering rules as
  other loads.
- The KV260 Linux core fetches two halfwords from one aligned word
  (`WIDE_FETCH=1`), which always lies in one page. The queue records
  the branch type, register indices and whether a low EXT can issue
  with the high halfword. An eligible load or store uses the extended
  byte displacement, including for SP-relative addressing. A memory
  fault restarts at the first prefix. Delay slots issue one halfword
  at a time.
- In the multicore design, `tlbi` acts on the local core only and
  shootdowns use inter-processor interrupts. Each core has a separate USP,
  SSP, PTBR, FAR, FSR, MMUCR and `%tp`. A remote write updates the
  resident L1 data and instruction bytes and clears any matching
  `ll.w` reservation (section 8.1).

## 11. Verification

### 11.1 Directed tests

1. `wremu-kv260` implements both personalities. In PE mode the existing
   tests (`make -C emulator check`) pass unchanged, and Grifo boot-test
   passes on the WikiReader machine.
2. New directed tests in `emulator/tools/` for extended mode: each
   privileged operation from user mode; frame placement on SSP, including
   a frame that straddles a page; `reti` to both modes; every row of the
   section 5.4 table (fault, fix the entry, restart, compare state);
   faults on prefetched instructions that never execute; A/D faults and
   retry; megapages; the PPN range check; ASID isolation; each `tlbi`;
   `ll.w`/`sc.w` success and failure; each double-fault stage (frame
   translation, vector read, handler fetch translation) and the latched
   record.
3. The RTL runs the same directed tests in Verilator with retire traces
   compared against wremu.

### 11.2 Same-binaries acceptance test

One frozen set of PE and FDPIC executables and libraries, identified by
hash:

1. The unchanged WikiReader image boots in PE mode on wremu-kv260 and on
   the KV260.
2. The MMU kernel runs the same Linux binaries in extended mode and
   exercises TLS (threads), signals, the emulated atomics under
   contention, and a multi-file compile.
3. Separately, on the extended system: demand paging, copy-on-write after
   `fork()`, and recovery from faults during system calls (section 9.2).

## 12. Open questions for review

1. Hardware-set A and D bits instead of faults: fewer faults per page,
   but the walker must write PTEs atomically.
2. Whether `ld.w %psr,%rs` in user mode should trap on an IE/IL change
   (as specified) or ignore those bits.
3. Supervisor access to user pages without a SUM-style enable bit.
4. Reservation granularity: the 16-byte L1 line, or one word.
5. `%tp` in special register 9 for the new ABI, or a general register.
