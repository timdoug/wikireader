# C33 ABI and code generation notes

The classic target implements the Epson GCC 3.3.2 ABI. C33ext keeps its
integer rules, type sizes and alignment, and adds a
[hard-float calling convention](#c33ext-scalar-floating-point) for
`-mc33mmu`. This applies to bare-metal and Linux C33ext code.

The sources for the classic ABI, in decreasing order of authority, are

1. **The 3.3.2 backend's own source**, extracted in the tree at
   `host-tools/gcc-3.3.2/gcc/config/c33/`. `c33.c`'s `function_arg` and
   `c33.h`'s `FUNCTION_ARG_ADVANCE` *are* the calling convention, written out
   in about forty lines with EPSON's own numbered comments explaining each
   rule. Read them before probing anything.
2. **The *S1C33 Family C33 PE Core Manual*** (Epson, 182pp; `s1c33.pdf`).
   The ISA reference: registers section 2, addressing modes section 5.5-5.6,
   branches section 5.14, per-instruction detail section 7. Section and page citations below
   refer to this. The manual documents the machine, not the ABI.
3. **Empirical probing** - compiling probe functions with the original
   `c33-epson-elf-gcc` 3.3.2 in `host-tools/toolchain-install/bin` and reading
   the generated assembly. Good for confirming a reading of (1); a poor way to
   *derive* the rules, because the interesting cases are the ones you do not
   think to write a probe for.

An earlier version of this file listed probing first and called the ABI
something that "must be derived by probing". That was wrong, and it cost
real time: the argument-passing rules were reconstructed one probe at a time,
generalised from single samples, and got two of them backwards before anyone
opened `c33.c`. Note that `grep` treats these files as binary - they contain
extended-ASCII - so `grep FUNCTION_ARG c33.h` silently finds nothing even
though the macro is right there. Use `python3` or `grep -a`.

The *S1C33E07 Technical Manual* (1015pp; `id001557.pdf`) covers the peripherals
and memory map - needed for the BSP and linker scripts, not for the backend.

Neither manual is vendored here: they are Epson documents, redistributed under
Epson's terms rather than this repository's. Download them from Epson's
microcontroller documentation site, or retrieve the archived copies from the
Internet Archive, and drop them wherever you like - nothing in the build reads
them. Citations in this repository give document title, section and page, so
they resolve against any copy.

Epson's compiler defines the classic calling convention. The modern
backends must interoperate with `samo-lib`, `mini-libc`, grifo's assembly
stubs and the prebuilt objects in `ROOT_IMAGE/`. The PE manual describes
the hardware, including the stack, flags and `ext`.

## Registers

16 general registers `%r0`-`%r15`, plus `%sp`, `%pc`, `%psr` and friends.
The 3.3.2 backend declares `FIRST_PSEUDO_REGISTER 19`: 0-15 are `%r0`-`%r15`,
16 is spare, 17 is the virtual arg pointer, 18 is the stack pointer.

| Registers | Role | Preserved across calls |
|---|---|---|
| `%r0`-`%r3` | callee-saved scratch | **yes** |
| `%r4`-`%r5` | return value (`%r4` low, `%r5` high) | no |
| `%r6`-`%r9` | four general argument words | no |
| `%r10`-`%r14` | fixed by 3.3.2, scratch in the modern compilers | no |
| `%r15` | **default data area pointer** (`__dp`) | - |
| `%sp` | stack pointer | - |
| `%v0`-`%v7` | C33ext scalar FP arguments, result in slot 0 | no |
| `%v8`-`%v11` | C33ext FP and SIMD locals | **yes**, all 128 bits |
| `%v12`-`%v15` | C33ext FP and SIMD scratch | no |

`%r13` is the static chain register: arguments reach `%r12` at most, and
the callee's `__dp` prologue writes only `%r14` and `%r15`. The `.plt` head
writes `%r13`, so a call with a static chain does not go through the
`.plt`; GCC's nested functions are local and never do.

`%r15` being the data pointer is the single most important fact about this
target - see *Data areas* below.

## Calling convention

* Single-word integer and pointer arguments use `%r6` through `%r9` in
  order, then the stack.
* `call` pushes the return address, so on entry incoming stack arguments start
  at `[%sp+4]`, not `[%sp]`:

  ```
  f_args(int a,int b,int c,int d,int e,int f)
      a..d -> %r6..%r9
      e    -> [%sp+4]
      f    -> [%sp+8]
  ```

* A `long long` occupies a register pair, low word first, and returns in
  `%r4`/`%r5`. Classic C33 passes and returns `double` in the same way,
  subject to the last-slot rule below. A classic `float` takes one general
  register and returns in `%r4`.
* **General register pairs can start at odd numbers.** A 64-bit argument
  in general registers starts at the next free word.

  ```
  f(u32, unsigned long long, u32)   ->  %r6, %r7:%r8, %r9
  ```

  `function_arg` does contain an alignment step -- `nbytes` is rounded up to
  `TYPE_ALIGN (type)` -- but `BIGGEST_ALIGNMENT` is 32, so nothing on this
  target has a natural alignment larger than a word and **the rounding is
  a no-op for every ordinary type**. An explicit `aligned` attribute can
  still request more; see the stack-alignment rule below. Deriving the
  register alignment from the argument's
  *size* instead, as V850 does, puts the pair in `%r8:%r9` and pushes the
  third argument onto the stack. That is invisible within one compilation --
  both halves agree with each other -- and only shows on a call to a
  3.3.2-built object.
* **Nothing is ever split between registers and the stack.** The 3.3.2
  backend does not define `FUNCTION_ARG_PARTIAL_NREGS` at all: an argument
  is wholly in registers or wholly in memory, and `function_arg` alone
  decides which. Any `TARGET_ARG_PARTIAL_BYTES` in the new backend must
  therefore return 0 unconditionally; a hook that computes its own answer
  will eventually contradict `function_arg`.
* **An argument starting in the last slot runs past `%r9`.** Since nothing
  is split, `function_arg` hands back a register of the argument's *full*
  mode, and a multi-word mode based at `%r9` simply continues into `%r10`
  and beyond. A `long long` takes `%r9:%r10`; a 16-byte `_Complex long
  double` based at `%r9` reaches `%r12`. A following integer argument still
  goes on the stack, so these are not general argument registers -- but
  `FUNCTION_ARG_REGNO_P` still has to cover `%r6`-`%r12`, or the later
  passes do not know an incoming argument lives there. See the
  `-frename-registers` note below.
* **Classic C33 has a last-slot exception for `double`.** A `DFmode`
  argument that would start in the last slot goes *wholly on the stack*
  and leaves `%r9` available for the next argument. A `long long` in
  exactly the same position takes `%r9:%r10`. Same size, same slot, opposite
  rules -- `function_arg` special-cases `DFmode` and `FUNCTION_ARG_ADVANCE`
  matches it:

  ```
  f(int, int, int, long long d, int e)   ->  d in %r9:%r10,  e on the stack
  f(int, int, int, double    d, int e)   ->  d on the stack, e in %r9
  ```
* **Vectors have the mode of an integer or BLKmode.** An integer vector of 1,
  2, 4, 8 or 16 bytes is passed as the integer of that size, aligned to the
  whole size: 8 bytes go in `%r6:%r7` or `%r8:%r9`, and 16 bytes in
  `%r6`-`%r9`. An argument that doesn't fit goes on the stack and takes the
  registers that are left. Vectors of floats and larger vectors are copied to
  the stack. In a record, `BIGGEST_FIELD_ALIGNMENT` aligns a vector to a word.
* **A record has the mode of a member of the same size**, or else an integer
  mode of 1, 2, 4 or 8 bytes, if the record is aligned for that mode and
  every member has a mode. An `aligned` attribute of 8 or 16 bytes aligns the
  register too. An empty C++ class takes one register.
* **Bit-fields have the layout of other ELF targets**: `elfos.h` sets
  `PCC_BITFIELD_TYPE_MATTERS`.
* `char`/`short` arguments are promoted to `int`. Narrow return values are
  sign-extended by the callee (`ld.b %r4,%r4`).
* The hardware stack minimum remains four bytes, but the modern compiler
  preserves a **16-byte outgoing-argument base**. Since `call` pushes a
  four-byte return address, a normal callee enters at 12 modulo 16 and a
  non-leaf frame is rounded to 12 modulo 16 to restore alignment before its
  own calls. Incoming stack arguments still begin at `[%sp+4]`; this extends
  the old ABI without moving ordinary parameters. It is what makes a
  `struct __attribute__((aligned(16)))` arrive at its promised alignment
  (`gcc.dg/pr84877.c`).

### C33ext scalar floating point

For `-mc33mmu`, the first eight eligible FP arguments go in slots 0 through
7 in source order. Each `float` takes one `%sN` slot. Each `double` or
binary64 `long double` takes one `%dN` slot. They share a single counter.
The ninth and subsequent FP arguments go directly on the stack with
ordinary word alignment. The general argument counter advances independently,
including for the hidden result pointer. A scalar FP result uses `%s0` or
`%d0`, including when returned from a variadic function.

| Prototype | Incoming registers | Result |
|---|---|---|
| `double f(double, int, float)` | `%d0`, `%r6`, `%s1` | `%d0` |
| `float g(int, int, int, double, int)` | `%r6`, `%r7`, `%r8`, `%d0`, `%r9` | `%s0` |

The rule follows the scalar machine mode. It includes records with
`SFmode` or `DFmode`, such as `struct { double x; }`. Integer-mode
records, complex numbers and C vectors keep their existing rules.
The variadic stack rule below takes precedence.

`%sN` and `%dN` are the low 32 and 64 bits of the same `%vN`. A scalar
write clears the higher lanes. A function that writes any part of
`%v8` through `%v11` must restore the entire register before it returns
or tail-calls. Save only the registers used, with `vst.q` and `vld.q`.
DWARF numbers 32 through 47 name the full registers. The `f` constraint
selects a scalar register for inline assembly.

### Variadic calls and `__builtin_apply`

Every anonymous argument is on the stack, where `va_arg` finds it, and so
is the last named argument before them: this target defines neither
`TARGET_STRICT_ARGUMENT_NAMING` nor `TARGET_PRETEND_OUTGOING_VARARGS_NAMED`,
so in GCC's `calls.cc` and `function.cc` that argument counts as anonymous
on both sides of the call.  `c_varargs (u32 n, ...)` takes `n` from `[%sp+4]`.
The named arguments before the last use their usual registers. On C33ext,
`f(double a, float b, double c, ...)` takes `a` in `%d0`, `b` in `%s1`,
`c` at `[%sp+4]` and its first anonymous word at `[%sp+12]`.

`__builtin_apply` forwards a prototyped function's arguments. It can't
forward anonymous stack arguments to a typed destination that expects
registers.

### Structures

The register/stack boundary for an aggregate is **not a size limit**. It is
`function_arg`'s first test: `if (mode == BLKmode) return 0`. So the question
is only whether GCC gave the record a scalar mode, which `compute_record_mode`
does when the size matches a machine mode exactly. A 3-byte struct is BLKmode
and goes on the stack; a 4-byte struct is `SImode` and goes in a register.

| type | mode | where |
|---|---|---|
| `struct { char a,b,c; }` | BLK | stack |
| `struct { int a; }` | SI | one register |
| `struct { char a[5]; }` | BLK | stack |
| `struct { int a,b; }` | DI | register pair |
| `struct { int a; char b; }` | DI | register pair |
| `struct { int a,b,c; }` | BLK | stack |

* **A record with a scalar mode**: passed and returned in registers.
  `struct { int a, b; }` arrives in `%r6`/`%r7` and returns in `%r4`/`%r5`.
* **> 8 bytes, as a return value**: the caller supplies a hidden pointer to
  the return slot as the *first* argument in `%r6`, and the callee returns
  that same pointer in `%r4`. The 16-byte case observably uses `memcpy` to
  populate the slot.
* **> 8 bytes, as an argument**: copied onto the stack **by value** -- not by
  hidden pointer -- and it **consumes no argument register**. Scalars and
  large aggregates are two independent streams:

  ```
  h1(u32 a, struct S12 s, u32 b)  ->  a in %r6, s at [%sp+4], b in %r7
  h2(struct S16 s, u32 b)         ->  s at [%sp+4], b in %r6
  ```

  Note `b` in `%r7` in the first case: the struct did not take a register
  slot. This was originally documented as a hidden pointer, conflating it
  with the return convention above; the two are different.

**Two differences from 3.3.2** remain in GCC 16 and clang, on every C33
target:

* A struct or union of up to 8 bytes with a bit-field that crosses a 32-bit
  word boundary is passed in registers. The `compute_record_mode` function in
  3.3.2 gives such a type BLKmode, which places it on the stack; later GCC
  releases dropped that rule. The base type of the bit-field has to be
  `long long`, except in packed layouts:

  ```
  struct { long long a:40; long long b:24; }   3.3.2: [%sp+4]   now: %r6:%r7
  struct { int a:20; int b:20; }               the same in both: %r6:%r7
  ```

* A `char : 0` or `short : 0` member of a `packed` struct aligns the next
  member to a `char` or `short` boundary. The C front end in 3.3.2 aligns
  every zero-width bit-field to at least `EMPTY_FIELD_BOUNDARY`, 32 bits,
  which is a bug: without `packed`, the first struct below has 2 bytes in
  3.3.2 too.

  ```
  struct { char a; char :0; char b; }    packed   3.3.2: 5 bytes   now: 2
  struct { char a; short :0; char b; }   packed   3.3.2: 5 bytes   now: 3
  struct { char a; int :0; char b; }     packed   the same in both: 5
  ```

Both matter only for linking objects compiled by 3.3.2.

### Quad precision

`_Float128` (`TFmode`, IEEE binary128) exists in software, through libgcc's
soft-fp; 3.3.2 had no such type.  An argument is passed by reference, a
pointer to a copy in the argument's slot; a result is returned in memory,
through the hidden pointer in `%r6`.  A library call's arguments are
aligned to at most a word, the alignment of the typed C parameters of its
callee in libgcc. A complex quad (`TCmode`) argument is passed by
reference too: by value, the eight words of the argument would reach
`%r13` and `%r14`, the scratch registers of the `.plt` entries and the
`__dp` prologue of the C33 Linux ABI.

### Status: implemented and verified

`tests/abi/run-abi.sh` cross-links the two compilers in all four
combinations and **all of them agree**, on 36 emitted values, at `-O0`,
`-O1`, `-O2`, `-Os` and `-O3 -funroll-loops`. The full `gcc.c-torture`
execute and compile suites pass at all seven option sets with zero failures,
and `wiki.app` built with the fixed compiler renders a byte-identical screen.

The whole convention is four hooks in `c33.cc`, and each one mirrors 3.3.2:

| hook | rule |
|---|---|
| `c33_pass_by_reference` | false, except a quad or complex quad (`TFmode`, `TCmode`, which 3.3.2 lacks) - 3.3.2 has no such hook |
| `c33_arg_partial_bytes` | always 0 - 3.3.2 has no `FUNCTION_ARG_PARTIAL_NREGS` |
| `c33_function_arg` | BLKmode -> stack; align by `TYPE_ALIGN` (a no-op); `DFmode` past slot 3 -> stack; else `%r6 + nbytes/4` |
| `c33_function_arg_advance` | BLKmode adds 0; `DFmode` past slot 3 adds 0; else the rounded mode size |

Three things made this look much harder than it was, and are worth
remembering:

* **The "spurious 8-byte alignment" was a misreading.** The alignment step
  is 3.3.2's own and is correct; what was wrong was our extra condition
  `size <= UNITS_PER_WORD && arg.type`, which sent every 8-byte typed scalar
  down the `align = size` path. The fix is to delete the condition, not the
  alignment.
* **The apparent self-contradiction between `function_arg` and
  `arg_partial_bytes` was not a design problem to solve.** 3.3.2 has no
  partial-bytes hook at all, so the answer is simply 0. An earlier attempt
  tried to make the two hooks agree by teaching `arg_partial_bytes` about
  straddling, which is a rule the ABI does not have.
* **The three "divergences" were symptoms of one cause.** They were derived
  separately by probing and looked like three unrelated special cases
  needing three separate fixes. In the source they are three lines of one
  function.

### `_Complex double` is no longer a divergence - and it retired the ICE

An earlier version of this file recorded `_Complex double` as a deliberate
divergence: 3.3.2 passes it by value in `%r6`-`%r9`, the new backend passed
it by reference, and that was called acceptable because nothing on the
device uses `_Complex`. Removing `c33_pass_by_reference` fixed it along with
everything else, and the four-combination cross-link confirms it.

That also silenced the only ICE in the compile suite. `pr110266` ICEd in
`expand_builtin_cexpi` at `expr.cc:9343`, and `tests/FAILURES.md` argued at
some length that it was upstream's bug, on the grounds that the 16-byte
`_Complex double` was passed *in memory*, so expand had to take the address
of a `COMPLEX_EXPR` rvalue and `get_inner_reference` cannot. The mechanism
was right; the conclusion was not. Passing it in memory was **our** bug, and
with the ABI fixed the value goes in registers and expand never needs its
address. `pr110266` now passes at all seven option sets.

The lesson is narrow and specific: an ICE reached through a target-dependent
path is not upstream's until the target's own behaviour on that path has
been checked against the oracle. "The ABI is right (>8 bytes to memory,
inherited from gcc 3.3.2)" was asserted without checking, and it was the one
load-bearing claim in the argument.

### Why `FUNCTION_ARG_REGNO_P` has to cover `%r6`-`%r12`

Getting the argument rules right made an old latent bug reachable, and it is
the kind that only appears under one optimisation flag.

`df` marks every register satisfying `FUNCTION_ARG_REGNO_P` as defined on
entry to the function; that is what tells the later passes an incoming
argument lives there. The macro said `6..9`, the documented set. But because
nothing is split, an argument based at `%r9` continues into `%r10` and past
it - so in `check_float (int, _Complex float a1, ..., a5)` the argument `a2`
arrives in `%r9:%r10`, and `-frename-registers` cheerfully took `%r10` as a
scratch:

```
	xld.w	%r10,[%sp+60]      ; regrename thinks %r10 is dead
	...
	ld.w	%r1,%r10           ; reads a2's high word -- now garbage
```

`complex-7` catches it. It aborts at `-O3 -funroll-loops` - which implies
`-frename-registers` - and passes at plain `-O3`, at `-O3 -fweb`, and at
`-O3 -funroll-loops -fno-rename-registers`. It is not about unrolling, and
`complex-7` contains no loops.

## Stack frame

*Authoritative source: core manual section 2.4, pp. 7-9, and section 7 p. 64.*

* `%sp`'s two low bits are **fixed at 0 and read-only** - the stack is always
  word-aligned by hardware.
* `push` is `SP -= 4` then store; `pop` is load then `SP += 4`.
* `pushn %rN` pushes `%r0`...`%rN` as a block (so `pushn %r2` does `SP -= 12`);
  `popn %rN` is the inverse. Saving all four callee-saved general registers is
  `pushn %r3` / `popn %r3`.
* `call` does `SP -= 4; PC -> [SP]`, and `ret` does `[SP] -> PC; SP += 4`. The
  return address lives **on the stack**, not in a link register - which is why
  incoming stack arguments start at `[%sp+4]`.
* **`add %sp,imm10` and `sub %sp,imm10` scale the immediate by 4**:
  `sp <- sp + imm10 * 4`, with `imm10` zero-extended. The original compiler
  emits the byte count as a comment, which is the giveaway:

  ```
  sub %sp,4    ;16
  sub %sp,8    ;32
  ```

  An easy source of 4x frame-size bugs.
* These two forms are **not `ext`-extensible** (the manual lists both extension
  rows as "Unusable"), so a single instruction can only move `%sp` by at most
  1023 * 4 = **4092 bytes**. Larger frames need a scratch register and
  `ld.w %sp,%rs`.
* `add %sp,imm10` affects **no flags**, so it can be scheduled freely around a
  comparison.
* Interrupts push both PC and PSR (`SP -= 8`); `reti` pops both.
* Leaf functions that need no frame emit no prologue at all.
* Preserved registers are allocated from `%r0` upward. Ordinary functions save one
  contiguous block through its highest used preserved register, including
  `%r3` when it is the frame pointer, using `pushn`/`popn` on all core types.
  This retains the established frame layout and unwind implementation.
  Register preservation and sixteen-byte call alignment are unchanged.
* `pushn %rN` leaves `%r0` at the new `%sp` and `%rN` highest. The CFI says
  so: the CFA is the caller's `%sp` (entry `%sp` + 4), the return address is
  at CFA-4 in a DWARF column of its own (22, one past the hard registers), and
  `%ri` is at CFA - 4 * (N + 2 - i): `pushn %r3` puts `%r0` at CFA-20.

## Exceptions

*Implemented in `c33.cc` (`c33_expand_eh_return`) and `c33/linux.h`.*

* The Linux compiler unwinds with DWARF tables; the bare-metal compiler keeps
  GCC's setjmp/longjmp scheme, and with it a frame pointer in any function
  compiled with exceptions.
* A landing pad receives the exception pointer and selector in **`%r4` and
  `%r5`**, the return value registers, as on i386 and m68k.
* `__builtin_eh_return` passes the stack adjustment in **`%r13`**. A function
  that calls it saves `%r0`-`%r5` with one `pushn %r5`. Its ordinary return
  reloads only `%r0`-`%r3` (`%r4` holds its return value) and steps over the
  other two slots; its unwinder return reloads all six, adds `%r13` to `%sp`,
  and `ret`s to the handler address stored where that `ret` pops.

## Atomics

* On the PE core, 1-, 2- and 4-byte atomics are inline and lock-free: the
  sequence saves `%psr`, masks interrupts with `psrclr 4`, does its load and
  store, and restores `%psr`. That is atomic on a single core, and the C33 has
  no privilege level that would stop user code masking interrupts. GCC builds
  every operation from the compare-and-swap and exchange patterns.
* On the extended core (`-mcore=c33mmu`, kv260/MMU.md) user code cannot mask
  interrupts, so the same operations are `ll.w`/`sc.w` loops. A byte or a
  halfword is updated inside the aligned word holding it: the loop compares
  and replaces only the field's bits.
* An `_Atomic` or `std::atomic` type of 8 bytes is aligned to 8. A plain
  `long long` or `double` keeps the alignment of 4. An 8-byte atomic at a
  multiple of 8 is lock-free: `ll.d`/`sc.d` on the extended core, and two word
  accesses in one masked sequence on the PE core. An 8-byte atomic at any
  other address takes a lock in `libatomic`. The address alone decides, so all
  code that accesses one object has to follow this rule. LLVM emits the
  lock-free sequence inline when the type is aligned to 8. GCC calls
  `__atomic_load_8` and the other functions of `libatomic`, which check the
  address (`files/libatomic/config/c33/`), and `atomic_is_lock_free` gives the
  answer for an address at run time. The bare-metal GCC is built without
  `libatomic`. A program that contains a static `libatomic` from before this
  rule takes the lock at every address, and has to be linked again before it
  shares such an object with new code.
* Larger operations use the Linux toolchain's `libatomic`, with pthread
  mutexes; they are not lock-free or process-shared.
* The memory model of each operation is kept. Release semantics put a barrier
  before the sequence and acquire semantics one after it, and
  `__atomic_thread_fence` is the same barrier. On the extended core the
  barrier is `fence` (kv260/MMU.md section 7); on the PE core, a single core,
  it is a compiler barrier and emits no instruction.

## Native Linux TLS

Linux uses ELF TLS with musl's threads. The general-register calling convention
is unchanged: `%r2` remains callee-saved and available to the allocator. The
bare-metal compiler continues to use GCC's emulated TLS.

The thread pointer is read inline from the aligned A0 RAM word at
`0x00001fbc`, reserved by the kernel outside the IRAM allocator. GCC emits
`xld.w %rN,0x1fbc; ld.w %rN,[%rN]` and can combine or hoist reads within
a thread. libc uses the same builtin for `__get_tp`. Context switches
publish the incoming thread's TLS base with interrupts disabled. On this UP
NOMMU machine, an aligned read returns the caller's TP even if it is
preempted between loads. Syscall 244 (`c33_set_tls`) sets TP.
`CLONE_SETTLS` initializes the child's TP;
otherwise clone inherits it. Exec clears TP before the new loader initializes
it. `PTRACE_GET_THREAD_AREA` and `PTRACE_SET_THREAD_AREA` use index zero and
a pointer to a 32-bit word.

Variant I: TP points just past `struct pthread`, whose last member is the
DTV pointer, and the 8 bytes from TP are the TCB's. The first static TLS block
starts at `align_up(8, PT_TLS.p_align)` relative to TP. Each subsequent
module's placement is chosen by ld.so. TLS symbol values are offsets within
their module's template, including the valid offset zero.

| Relocation | Value |
|---|---|
| `R_C33_TLS_DTPMOD32` (35), `tlsmod(symbol)` | DTV ID of the module; ld writes 1 for a symbol an executable defines |
| `R_C33_TLS_DTPREL32` (36), `tlsoff(symbol)` | Offset within that module's TLS |
| `R_C33_TLS_TPREL32` (37), `tlsie(symbol)` | Offset from TP, resolved by ld.so |
| `R_C33_TLS_LE32` (38), `tlsle(symbol)` | Executable's offset from TP, resolved by ld |

Local-exec and initial-exec add an offset to the inline TP read.
Initial-exec offsets for an executable's own locally bound TLS resolve
at link time; imported offsets are dynamic relocations.
Global-dynamic passes a `{module, offset}` pair to `__tls_get_addr`.
Local-dynamic uses `{this module, 0}` (`tlsmod(0), 0`), giving all variables
in a function a common base lookup, followed by link-time `tlsoff` offsets.
`.tdata`/`.tbss` form `PT_TLS`; ordinary address
relocation and FDPIC load-map translation must never handle TLS offsets.

FDPIC unwind tables are shared text, as SH's are, and hold no address the
loader relocates. An FDE reaches its code PC-relative, and the LSDA its
landing pads relative to the function. A type_info or a personality routine
is reached through a word of its own in the data segment, by its offset
from `__dp` (`DW_EH_PE_indirect | DW_EH_PE_datarel`); a personality
routine's word holds its descriptor (`funcdesc`). Two relocations carry
these:

| Relocation | Value |
|---|---|
| `R_C33_REL32` (39), `.4byte symbol - .` | Distance from the word to the symbol, within a segment |
| `R_C33_DPREL32` (40), `.4byte doff(symbol)` | Symbol's offset from `__dp`; the symbol is in this module's data |

Dynamic modules carry a `PT_GNU_EH_FRAME` header and ld's sorted search
table, both in the read-only segment. The unwinder finds them through
`dl_iterate_phdr` and the load map, as on FRV, and takes `__dp` for
`datarel` from the load map's `got_value`. A static program's `crtbeginT`
registers its frames with `__dp`.
The FDE itself retains its ordinary absolute runtime relocations.
The optional shared `libgcc_s.so.1` unwinder discovers frames through
`dl_iterate_phdr`; libc loads it on the first cancellation. Ordinary
C links use `--as-needed` and do not require it at startup. Static links
use `crtbeginT` and explicit registration in the static unwinder. The
unwinder recognizes the kernel's `rt_sigreturn` trampoline and restores
registers from the signal frame, so cancellation can unwind a signal handler.

C33 FDPIC lookup finishes inside the `dl_iterate_phdr` callback, which
musl runs one at a time, so a concurrent `dlclose` cannot remove a module during lookup.
There is no allocated FDE index, sorting pass or retained FDE pointer cache.
Each table costs 12 bytes plus 8 bytes per FDE, shared with the module's text.
Older eight-byte headers without search tables retain linear FDE lookup.
Static frame registration keeps libgcc's existing indexing path.

## Condition codes

*Authoritative source: core manual section 2.3, pp. 5-6.*

PSR carries a conventional NZCV set in its low bits, plus interrupt state:

| Bit | Flag | Set by |
|---|---|---|
| 0 | `N` | bit 31 of the result of a logical, arithmetic or shift op |
| 1 | `Z` | result is zero |
| 2 | `V` | signed overflow/underflow; **reset to 0 by logical ops** |
| 3 | `C` | unsigned carry/borrow |
| 4 | `IE` | interrupt enable |
| 11:8 | `IL` | interrupt level |

This maps cleanly onto GCC's `MODE_CC` scheme, which is what replaces the
`cc0` the 3.3.2 backend used:

* a full `CCmode` for `cmp`, giving signed and unsigned conditions
  (`jrgt`/`jrge`/`jrlt`/`jrle` and `jrugt`/`jruge`/`jrult`/`jrule`);
* a `CC_NZmode` for logical and shift results, where only `N` and `Z` are
  meaningful - `V` is forced to 0 and `C` is untouched, so unsigned
  comparisons must not be allowed to use it.

Getting that second mode right is what stops the compiler folding a `cmp`
into a preceding `and`/`or` and then branching on `C`.

## Data areas - the distinctive part

The C33 has several "data areas" addressed relative to a base register, so that
globals can be reached without materialising a full 32-bit address. With
`-mno-edda32`, GCC uses the *default data area* based on `%r15`:

```c
int g; int rd(void) { return g; }
```
```
	ext doff_hi(g)
	ext doff_lo(g)
	ld.w	%r4,[%r15]
```

The two `ext` prefixes supply the offset from `%r15`; these become the
`R_C33_DH` / `R_C33_DL` relocation pair. Under `-medda32` ("no default data
area") the compiler instead materialises the absolute address:

```
	xld.w	%r4,g          ; R_C33_H / R_C33_M / R_C33_L triple
	ld.w	%r4,[%r4]
```

`-medda32` is the bare-metal compiler's default (`MASK_EXT_32` in
`common/config/c33/c33-common.cc`), and `samo-lib` builds with it:
`samo-lib/Mk/rules.mk` passes `-mc33pe` and neither option. `-msep-data` and
`-mfdpic`, the Linux defaults, use the `%r15`-relative form. Both modes must
work.

Analogous `g`/`s`/`t`/`z` areas exist (`R_C33_GL`, `R_C33_SH/SL`,
`R_C33_TH/TL`, `R_C33_ZH/ZL`) selected by the `-mezda`/`-metda`/`-mesda`
switches and by section attributes. `samo-lib` does not appear to use them, so
they are lower priority than the default area.

### `-msep-data`: shareable text

On a machine with no MMU, a program whose text contains absolute addresses
has to be copied and relocated for every process. `-msep-data` removes those
addresses, so one copy of the text can be mapped read-only and shared
between processes, each with a data segment of its own that `%r15` points
at. It is the base of `-mfdpic` (below), which is how Linux uses it; the
linker script defines `__dp` as the start of the data segment.

- Loads and stores of writable variables in `.data`/`.bss` use the default
  data area (`[%r15]` plus `doff_hi`/`doff_lo`). The linker has already
  resolved these offsets, so the loader does nothing.
- Every other address is loaded from the constant pool, which `-msep-data`
  puts in `.data`: `ld.w %rd,[%r15 + doff(.LCn)]`, where `.LCn: .long sym`.
  This covers functions, string literals, read-only variables and labels.
  It also covers the addresses of writable variables, because
  `%r15 + doff` needs an `add`, and `add` clobbers the flags (see above).
  The pool words are ordinary data relocations.
- Read-only data that holds an address goes to `.data.rel.ro`, as under
  PIC. Jump tables stay in text: each entry is the case's offset from the
  table, and `casesi` adds the table's address back.
- Calls and jumps stay `xcall`/`xjp`, which are PC-relative.

`c33_legitimate_constant_p` rejects symbolic constants in this mode, so GCC's
generic code sends them to the pool. `c33_sep_data_symbol_p` decides what
`%r15` may reach. The move output routines stop with an internal error if an
absolute symbol reaches them anyway. The linker refuses a `doff` below `__dp`.
`-msep-data` excludes `-medda32`.

### `-mfdpic`: shared libraries

Linux userland is FDPIC ELF: an executable and each shared library it uses
is a module with a text segment, shared by every process, and a data
segment of its own per process, placed independently of the text. `-mfdpic`
is `-msep-data` plus the rules that let code in one module call another.
It is the default for `c33-linux-musl`; `-mno-fdpic` still builds the
older static code. The object's ELF header carries `EF_C33_FDPIC` (1), and
the FDPIC linker refuses objects without it.

- **`%r15` is the module's.** It holds the address of the module's `__dp`,
  the first byte of its data segment, where `.got` begins. Data the module
  defines is reached as under `-msep-data`. Data another module may define,
  or preempt (`!SYMBOL_REF_LOCAL_P`), is reached through a pool word holding
  its address, which the dynamic linker fills in. There are no copy
  relocations. A shared library's words holding its own addresses are
  `R_C33_RELATIVE` (34), first in `.rela.dyn` and counted by
  `DT_RELACOUNT`; an executable relocates its own from its `.rofixup` list.
- **A function pointer is the address of a descriptor**, eight bytes of
  `{entry point, %r15 of the defining module}`. Words holding a function's
  address in the pool, in initialised data and in the unwind tables'
  words are written `.long funcdesc(f)` (`R_C33_FUNCDESC`), as SH writes
  `f@FUNCDESC`, and a function has one canonical descriptor per program.
  The constructor tables (`.init_array`, `.fini_array`) are the exception,
  as on ARM FDPIC: the compiler's constructor hook writes entry points,
  which musl's startup code and `ld.so` call with the module's own
  `%r15`.
- **An indirect call** loads the callee's `%r15` from the descriptor, then
  its entry point into `%r14`, and calls it:
  `xld.w %r15,[%rP+4]; ld.w %r14,[%rP]; call %r14`.
- **A direct call to a function the module may not define** is an ordinary
  `xcall`. If the linker finds the callee in another module, it points the
  call at a 16-byte `.plt` entry, which loads a descriptor from `.got`
  through the caller's `%r15`, sets `%r15` and jumps. `%r14` is its scratch
  register: it is call-clobbered and never carries an argument. A call to a
  function the module defines, and nothing preempts, needs no `.plt`.
- **The caller restores `%r15`** after any call that may have entered
  another module: every indirect call, and every direct call to a symbol
  that is not `SYMBOL_REF_LOCAL_P`. The restore is part of the call pattern
  (`call_fdpic` and friends), from a copy of the entry `%r15` that the call
  cannot clobber, in `%r0`-`%r3` (constraint `c`). If that copy spills,
  LRA loads it before the call into a preserved register. An explicit frame
  read inside a call pattern is insufficient: GCC's DSE clears those reads
  when recording the call's implicit memory effects, and can delete the
  initialization store.
  A separate restore would not do: `-msep-data` code reads `%r15` through
  every pool load without the RTL saying so, and the scheduler could put
  one of those between the call and the restore. For the same reason these
  calls have no delay slot. Landing pads, nonlocal-goto receivers and
  `__builtin_setjmp` receivers restore `%r15` too.
- **No sibling call to another module**, since the callee would return to
  our caller with its own `%r15`.
- **Exception tables** encode every pointer absolutely; they live in the
  data segment, where they are relocated. A global datum, a `type_info`,
  is reached through a `DW.ref` word (`DW_EH_PE_indirect`). The CIE holds
  the personality routine's descriptor directly (`ASM_PREFERRED_EH_DATA_FORMAT`
  code 2), since the unwinder calls it through a C function pointer.

The kernel starts a program with its load map in `%r6`, the interpreter's
in `%r7` (zero for a static program) and the interpreter's dynamic section
in `%r8`, and a signal handler with its descriptor's entry point and
`%r15`. `ld.so` enters the program with the same `%r6` and `%r7`, and with
`_dl_fini`'s descriptor in `%r9`. Startup code has no `%r15` and no
PC-relative data addressing: it hands `__self_reloc` the link-time bounds
of its `.rofixup` list, which is translated through the load map, and the
relocated `__dp` that returns is its `%r15`.

### The C33 Linux ELF ABI: the extended core

The extended core (kv260/MMU.md) has an MMU, so its Linux loads each module
whole, text then data at fixed offsets from each other, and runs ordinary
ELF programs. `c33mmu-linux-musl` builds them; `-mcore=c33mmu` is the
default there and `-mfdpic` is refused. Objects carry `'M'` in the top byte
of `e_flags` (`EF_C33_CORE_MMU`), and the linker's `elf32-c33linux` format
takes only those. Calls use the [C33ext FP registers](#c33ext-scalar-floating-point).
Code is `-msep-data` code, and the FDPIC rules for data
and for calls between modules carry over, with these differences:

- **`%r15` is computed at function entry**, in each function that reaches
  it. A `%pc` read in the delay slot of `jp.d` gives the address of the word
  after the slot, which holds `__dp - .` (`R_C33_REL32`):

  ```
  jp.d   .+8
  ld.w   %r14,%pc
  .long  __dp-.
  ld.w   %r15,[%r14]
  add    %r15,%r14
  ```

  Functions are 4-byte aligned, which aligns the word. A function reaches
  `%r15` when one of its instructions loads a symbolic address or a call in
  it restores `%r15`; jumps and direct calls are PC-relative.
- **The address of a symbol bound in the module is `%r15` plus its
  offset**, a link-time constant, so it needs neither a pool word nor a
  dynamic relocation. This covers labels, jump tables, static and hidden
  data and functions, and `__ehdr_start`; preemptible and weak undefined
  symbols stay in the pool, and TLS symbols have forms of their own:

  ```
  ld.w   %rd,%r15
  ext    dpoff_h(sym)
  ext    dpoff_m(sym)
  add    %rd,dpoff_l(sym)
  ```

  The offset is 32 bits and may be negative (text precedes `__dp`). The
  `add` writes the flags, so `dp_address` is an insn of its own. The
  bootstrap of glibc's `ld.so` computes the load address and `_DYNAMIC`
  this way, before any relocation is applied.
- **Loads of an imported address can share a pool word.** GCC puts
  references to the same public symbol in one hidden COMDAT group per
  module, in `.data.rel.ro`. Linkers that implement section garbage
  collection can discard a group when they discard its last user.
  The loader still resolves the original symbol with `R_C33_32`.
  This doesn't change symbol interposition or require a new relocation.
  Static weak references stay separate because their names are local
  to a translation unit. Run
  `python3 tools/check-imports.py PREFIX --qemu PATH_TO_QEMU_C33` from
  this directory to test the linked result.
- **Large data is out of the direct form's reach.** `[%r15]` with two
  `ext` prefixes reaches 64 MB past `__dp`. A writable variable of more
  than `-mlarge-data-threshold` bytes (65536 by default), or of a size not
  known at compile time, goes in `.ldata` or `.lbss` and is reached with
  `dp_address`, the 32-bit offset. The linker script puts `.lbss` after
  `.bss`, and `.ldata` in a separate segment after that. The section
  names and the threshold are those of x86-64's medium code model. A
  variable defined by top-level asm (a `":"` operand) is in a section not
  known at compile time, and is reached the same way.
- **A function pointer is an entry address**, in the pool, in data and in
  the unwind tables. An indirect call is `call %rP`, and the caller restores
  `%r15` after it.
- **`-pg`** makes each function call `_mcount` on entry, after the incoming
  arguments are copied, with the function's return address as the argument.
  The return address of that call identifies the function.
- **The `.plt`** is 16-byte entries, each of which reaches a `.got.plt`
  slot PC-relative and jumps through it, with `%r14` and `%r15` as scratch:

  ```
  jp.d   .+8
  ld.w   %r14,%pc
  .long  slot-.
  ld.w   %r15,[%r14]
  add    %r15,%r14
  ld.w   %r14,[%r15]
  jp     %r14
  ```

  Each slot is a word with an `R_C33_JMP_SLOT` (41) relocation.
  `.got.plt` starts with three words, the second and third written by glibc's
  `ld.so` (the module's link map and the resolver's address), and the
  slots follow in the order of their relocations. A slot holds the address
  of the head of `.plt` until it is bound, so the head runs with the
  slot's address in `%r15`:

  ```
  jp.d   .+8
  ld.w   %r14,%pc
  .long  .got.plt-.
  ld.w   %r13,[%r14]
  add    %r13,%r14        ; .got.plt
  sub    %r15,%r13        ; the slot's offset in .got.plt
  xld.w  %r14,[%r13+8]
  jp     %r14             ; the resolver
  ```

  glibc binds lazily: a slot's relocation is `(%r15 - 12) / 4` times 12
  bytes into `.rela.plt`, and the resolver saves and restores `%r6`-`%r12`.
  musl binds every slot at load. `DT_PLTGOT` is the start of `.got.plt`,
  which follows the end of RELRO, so the slots stay writable after
  relocation; `-z now` places it inside RELRO.
- **Executables are PIE** unless linked `-static`, which links an `ET_EXEC`
  at 0x10000. Words holding addresses in the same module are
  `R_C33_RELATIVE`, or plain words in a static executable. Linux ELF
  doesn't use `.rofixup`.
- **The linker groups repeated imports.** The `DT_RELACOUNT` relative
  relocations still come first in `.rela.dyn`. In each following run of
  independent `R_C33_32` writes, GNU ld groups references to a symbol
  and orders them by destination. The loader can look up the symbol once
  and apply each word's addend. It also accepts ungrouped input. A run
  with overlapping destinations keeps its original order. The linker
  leaves TLS relocations in place and doesn't change `.rela.plt` order.
- **Text relocations are allowed.** A word holding an address in a
  read-only segment gets a dynamic relocation, and the module
  `DT_TEXTREL`; `-z text` makes that an error and `--warn-textrel` a
  warning. glibc's and musl's `ld.so` make the segment writable while
  relocating a library; musl does not relocate the text of the program.
- **Nested functions use trampolines on the stack.** The trampoline loads
  the static chain into `%r13` and jumps through `%r14`; GCC marks the
  object's stack executable, and the program's `PT_GNU_STACK` gets `PF_X`.
  After writing one, GCC emits `fence`, the extended core's
  `__clear_cache`, which discards instructions already fetched.
- **The thread pointer is `%tp`**, special register 9, readable and
  writable in user mode. The TLS layout is the PE core's.
- **Exception tables are PC-relative** (`DW_EH_PE_pcrel | DW_EH_PE_sdata4`),
  with a global datum's word in the data segment.

The kernel starts a program with the stack vector at `%sp`, the only
register the start code reads. musl's `ld.so` is `/lib/ld-musl-c33mmu.so.1`
(`c33mmu-linux-musl`) and glibc's `/lib/ld-linux-c33mmu.so.1`
(`c33mmu-linux-gnu`, linux/glibc/).

## The `ext` prefix mechanism

*Authoritative source: core manual section 5.6, pp. 25-30.*

C33 instructions are 16 bits. Larger immediates come from up to **two**
preceding `ext imm13` instructions, each carrying 13 bits. Three or more `ext`
in a row raises an undefined instruction exception. An `ext` before an
instruction that does not accept extension executes as a `nop`.

```
xld.w %r4, 0x12345678
    ext 0x246      ; bits 31:19
    ext 0x1159     ; bits 18:6
    ld.w %r4,0x38  ; bits  5:0
```

The extension rules differ per operand class, and the differences matter:

| Operand | +1 `ext` | +2 `ext` |
|---|---|---|
| `imm6` | 19-bit, **zero**-extended | 32-bit: `imm13(1)`:`imm13(2)`:`imm6` |
| `sign6` | 19-bit, **sign**-extended from `imm13` MSB | 32-bit, signed |
| `[%rb]` | + 13-bit zero-extended displacement | + **26-bit** zero-extended displacement |
| `[%sp+imm6]` | 19-bit | 32-bit - low bits forced to 0 per transfer size |
| `sign8` (PC-relative) | 22-bit signed | 32-bit signed |

Three traps for the backend:

1. **`sign6` changes meaning when extended.** Unextended, the top bit of
   `sign6` is the sign. Extended, that bit is *data* and the sign comes from
   the `ext`. Same for `sign8` in branches.

2. **Extended register-to-register ops are not accumulate.** Plain
   `add %rd,%rs` is `rd += rs`. But `ext imm13; add %rd,%rs` is
   `rd = rs + imm13` - the manual is explicit that "the content of the `rd`
   register does not affect the arithmetic operation performed". The extended
   form is a *two-operand* instruction with a different data flow, so it needs
   its own `define_insn`, not a variant length on the register form.

3. **`[%sp+imm6]` is scaled by transfer size.** Unextended, `ld.h %rd,[%sp+imm6]`
   addresses `sp + imm6*2`, and `ld.w` addresses `sp + imm6*4`. When extended,
   the low bits are forced to zero instead. gas accepts byte offsets in the
   source and does the scaling, but frame-offset arithmetic in the backend must
   respect the resulting alignment restrictions.

PC-relative branch displacements are `sign8 x 2` (bit 0 always 0), extending to
22 or 32 bits.  The 22-bit quantity includes that fixed low bit, so its reach is
-2,097,152 through +2,097,150 bytes (a 4 MiB-wide range, not +/-4 MiB).

Consequences:

* An `x`-prefixed mnemonic (`xld.w`, `xcall`, `xadd`, `xcmp`, ...) is an
  assembler *pseudo-instruction* that expands to `ext` + base insn. The backend
  emits the `x` form and lets gas encode it - it does **not** emit `ext`.
* Relaxation therefore happens in the assembler, not the compiler. gas's
  `ext_remove.c` is a second pass that strips redundant prefixes.
* Instruction lengths are variable, which `define_insn` `length` attributes
  must account for when GCC computes branch ranges.

## Calls

| Form | Emitted for | Relocations |
|---|---|---|
| `scall label` | default (short call) | `R_C33_S_RH/S_RM/S_RL` |
| `xcall label` | `-mlong-calls` | `R_C33_RH/RM/RL` |
| `call %rN` | indirect through a register | - |

`samo-lib` builds with `-mlong-calls`, so `xcall` is the common case.

A short call reaches 2 MiB either way. In a Linux or FDPIC link, ld points
a short call or jump whose target is further at a stub, `ext; ext; jp`, in
a stub section placed before the caller's group of input sections (each
group spans less than 1.75 MiB, `--stub-group-size`). Every register
keeps the same value through the stub.

## Delay slots

Branches and calls have **one non-annulling delay slot**, selected by the `.d`
mnemonic suffix:

```
	scall.d	g
	ld.w	%r1,%r6     <-- executes as part of the call
```

The 3.3.2 machine description models this minimally:

```
(define_delay (eq_attr "needs_delay_slot" "yes")
  [(eq_attr "in_delay_slot" "yes") (nil) (nil)])
```

One slot, no annul-true, no annul-false. The replacement backend can keep the
same shape; `define_delay` still exists in modern GCC.

The PE manual further requires a slot instruction to take one cycle, avoid
memory, and need no `ext`.  GCC 3.3.2 enforces this per move alternative: its
register moves are eligible and its loads and stores are not.  The modern
port briefly reduced that policy to instruction length alone, which let a
two-byte `ld.w [%rN],%rM` or `ld.w %rM,[%rN]` enter a slot.  The current
`in_delay_slot` attribute checks both length and the load/store type; the
`delay-slot-memory.c` target test covers both directions.

## Assembler output requirements

* Emit `.size NAME,.-NAME`. The 3.3.2 backend emits `.size .NAME,.-.NAME` with
  a stray leading dot - binutils 2.10.1 accepted it and silently created a
  bogus *undefined* symbol carrying the size, leaving the real symbol at size
  zero. Modern gas rejects it. Do not reproduce this bug.
* Comments start with `;`.
* `-mc33pe` selects the PE core; `-mc33adv` the ADV core; plain `-mc33` the
  standard core.

## The C33 backend is a V850 fork - and V850 is still maintained

This is the single most useful structural fact about the port. EPSON derived
the C33 backend from NEC's V850 backend, and says so throughout:

```
/* C33: Quoted from v850.  */
/* C33: According to V850 for now.  */
        in gcc/config.gcc. ( reference to v850 )
```

The binutils side has the same ancestry - `include/opcode/c33.h` still opens
with `#ifndef V850_H` and carries commented-out `PROCESSOR_V850E` constants.

How close is the fork? Comparing the C33 files against the V850 files from the
*same* gcc 3.3.2 release, after normalising `v850`->`c33` in identifiers:

| File | V850 3.3.2 | C33 3.3.2 | Lines still verbatim |
|---|---|---|---|
| `.c` | 3443 | 4087 | 304 (7%) |
| `.h` | 1538 | 2348 | 832 (35%) |
| `.md` | 1961 | 1242 | 465 (37%) |

So it is a *heavily* modified fork, not a light rename - line-level rebasing
onto modern V850 is not viable. What carries over is the **architecture of the
solutions**, and modern V850 still has all of it:

* `v850-modes.def` defines `CCZ` and `CCNZ` - precisely the two-mode `MODE_CC`
  scheme C33's PSR needs (see *Condition codes*).
* The small data area machinery (`v850_data_area`, `DATA_AREA_SDA/TDA/ZDA`,
  the section-kind handling and `__gp`/`__ep` relative addressing) is intact.
  C33's "default data area" via `%r15` is the same idea with another base
  register.
* `-mlong-calls` already exists and means the same thing.
* Section attributes and the `ghs` pragma scaffolding are still there.

**Therefore**: base the new backend on modern `gcc/config/v850`, not on a
generic minimal target like `moxie` or `or1k`. V850 already solves the two
hardest C33-specific problems - data areas and long calls - and its delay-slot
`define_delay` has the same one-slot non-annulling shape C33 needs.

The C33-specific work on top of that base is: the 16-register file and its
ABI (above), the `ext` prefix mechanism, PSR flag semantics, the `%r15`
default data area, and deleting V850's `e1`/`e2`/`e3v5` core variants in favour
of `c33`/`c33adv`/`c33pe`.

## Things that no longer exist in modern GCC

Carried over from the earlier survey of the 3.3.2 backend, these are the
constructs that force a rewrite rather than a port:

| 3.3.2 construct | Modern replacement |
|---|---|
| `cc0`, `NOTICE_UPDATE_CC` | `MODE_CC` with an explicit CC register |
| reload | LRA (reload was removed in GCC 16) |
| `TARGET_SWITCHES` | `c33.opt` |
| `REG_CLASS_FROM_LETTER`, `CONST_OK_FOR_LETTER_P`, `EXTRA_CONSTRAINT` | `constraints.md` |
| `PREDICATE_CODES` | `predicates.md` |
| `GO_IF_LEGITIMATE_ADDRESS` | `TARGET_LEGITIMATE_ADDRESS_P` |
| `define_function_unit` | DFA pipeline description, or drop it |
| text prologues via `TARGET_ASM_FUNCTION_PROLOGUE` | RTL prologue/epilogue |
| STABS debug output | DWARF |

## Verifying the new backend

The original compiler is a byte-exact oracle. The 143 files under `samo-lib`
and `wiki` that gcc 3.3.2 can compile give a ready-made corpus:

```sh
OLD=host-tools/toolchain-install/bin/c33-epson-elf-gcc
$OLD -S -Os -mc33pe -mlong-calls -fno-builtin -o old.s file.c
# ...compile the same file with the new backend, assemble both, compare .text
```

Expect *some* divergence - 20+ years of optimiser changes mean instruction
selection and scheduling will differ. The oracle is most useful for checking
**ABI conformance** (argument registers, frame layout, struct passing,
callee-saved sets) rather than literal instruction equality. Link-and-run
against the emulator in `emulator/` is the stronger functional check.
