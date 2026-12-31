# qemu-c33

QEMU's user-mode emulator for Linux programs of the C33's extended core,
the KV260 system's (`kv260/MMU.md`): ELF programs of `c33mmu-linux-gnu`
and `c33mmu-linux-musl`, with `M` in the top byte of `e_flags`. It runs
them on the build machine at translated speed, for large test suites and
builds, and a plugin compares it with wremu's core instruction by
instruction.

    host-tools/qemu-c33/build.sh            # in the Linux VM
    host-tools/qemu-c33/binfmt.sh           # register with binfmt_misc

Run `binfmt.sh` again after rebuilding the static emulator. The kernel
keeps the registered executable open for chroots. Until you refresh it,
a directly invoked QEMU can run a new instruction while a child started
through `execve` still gets `SIGILL` for the same instruction.

`build.sh` makes QEMU 11.2.0 from the release tarball, this directory's
`files/` (`target/c33`, `linux-user/c33`, the gdb features) and
`patches/` (the target's entries in QEMU's own files), in
`~/wr-linux/qemu-c33-work`:

- `qemu-11.2.0/build/qemu-c33` loads plugins.
- `qemu-11.2.0/build-static/qemu-c33` is linked statically, for
  binfmt_misc and glibc's tests.
- `libc33-lockstep.so` is the lockstep plugin.
- `libc33-profile.so` is the profile plugin.

Absolute paths in the guest resolve first under the sysroot of
`linux/toolchain-gnu.sh` (`QEMU_C33_SYSROOT` at build time,
`QEMU_LD_PREFIX` or `-L` at run time), where
`/lib/ld-linux-c33mmu.so.1` is.

## The target

`target/c33` decodes with wremu's tables, `emulator/c33_forms.h` and
`c33_pe_valid.h`, which `build.sh` copies in, and `translate.c` follows
the executor in `emulator/src/c33.c` case by case. One TCG instruction is
one unit: up to two ext prefixes, the instruction, and for a delayed
branch the slot instruction with the slot's own prefixes. A fault in the slot of
`call.d` or `ret.d` restores the stack pointer from the start of the unit,
so a unit restarts whole, which is what the kernel does. A
halfword or word can have any address, and a misaligned `ll.w`, `sc.w`,
`ll.d`, `sc.d` or line instruction raises `SIGBUS`; `ll.w`/`sc.w` are a
compare-and-swap against the value `ll.w` read, the reservation being the
16-byte line, and `ll.d`/`sc.d` are the same with eight bytes. The
instructions of chapter 8 of `kv260/MMU.md` are all there. Floating-point
operations use QEMU's softfloat, separate from the integer model in
`emulator/src/c33_float.h` that wremu runs, so lockstep compares two
implementations. The common vector instructions are TCG vector
operations, which become vector instructions of the build machine.
Binary32 sums, differences and products use softfloat, and the other
operations run the model in `emulator/src/c33_vector.h`. The vector unit
is always on, and every signal frame holds the registers. The line instructions
check destination alignment before accessing memory. Only `copyu.w`
accepts an unaligned source. It probes the first and last byte in
order, then snapshots the source before any overlapping store. A fault
leaves the base register unchanged for a retry.

Guest core dumps keep the executable's ELF flags and include one
`NT_C33_VECTOR` note per thread. With the matching executable and core,
`p $v0.d[0]` in the C33 GDB reads the scalar double result and
`p $v11.w` reads all four words of a preserved register. QEMU can omit
file-backed text pages. If GDB's instruction cache shows zeros where a
cache line crosses the start of a section, use `set code-cache off` to
read those instructions from the executable.

User mode raises what the kernel turns into signals: `int 0` is the
system call (number in `%r4`, arguments `%r6`-`%r11`), `int 3` is
`SIGTRAP`, `int 1` and `int 2` are `SIGSEGV`, an undefined instruction or
a third ext is `SIGILL`, and a privileged one (`psrset 4`, `reti`, the MMU
registers) is `SIGILL ILL_PRVOPC`, except for the interrupt-masking
atomics of PE-core code, which `cpu_loop.c` performs the way
`linux/arch/c33/kernel/legacy-atomic.c` does. `ld.w %rd,%pc` outside a
delay slot is `SIGILL`.

`linux-user/c33` has the kernel's signal frame, `c33_set_tls` (244), the
generic syscall table with the `c33` ABI, and the address space of
`TASK_SIZE` 2 GiB. vfork is fork, so the stores of a vfork child are not
seen by the parent; the C33 kernel shares them.

## Lockstep with wremu

    qemu-c33 -d plugin -plugin libc33-lockstep.so[,fatal=on][,max=N] PROGRAM ...

`lockstep/c33-lockstep.c` links `emulator/src/c33.c` in, as the extended
core in user mode, with wremu's loads served from the guest's memory and
wremu's stores held back. Before each unit qemu runs, the registers and flags
wremu reached after the previous unit are compared with qemu's, and each
held store with the bytes in memory. After a SIMD or scalar FP instruction the
checker compares all 128 bits of every vector register. Then wremu runs the unit. At `int 0`,
a signal frame and any exception wremu takes, the kernel's part, wremu's
state is set to qemu's. With other threads running, `ll.w`, `sc.w`, `ll.d`
and `sc.d` units are not compared, since the word can change between the two. The
summary at exit counts units and differences; `fatal=on` exits with status
3 at the first difference.

The programs of `linux/glibc/tests.sh` run without a difference, and so
does `../toolchain-c33/llvm/tests/vector/` built for Linux with `main.c`. A
wrong borrow flag injected into `sub` is reported at the 90th unit.

    lockstep/fuzz.py --seed N --count N emulator/c33_forms.h \
        emulator/c33_pe_valid.h > fuzz.S
    c33mmu-linux-gnu-gcc -static -o fuzz fuzz.S lockstep/fuzz-main.c

builds a program of random instructions, drawn from every valid encoding
of wremu's tables: ext prefixes, register and immediate arithmetic, loads
and stores on a buffer and the stack, bit operations, special registers,
flag writes, pushes and pops, delayed and undelayed branches with their
slots, `fill.w`, `copy.w`, `copyu.w`, `ll.w`,
`sc.w`, `ll.d`, `sc.d` and `fence`, binary32 and binary64 with special values, and the
divide, bit count, CRC and pixel instructions. Under the plugin, each
unit is compared.

## Profiles

    qemu-c33 -plugin libc33-profile.so,out=counts.txt PROGRAM ...
    profile/profile.py counts.txt PROGRAM

`profile/c33-profile.c` counts the executions of each translated block,
and `profile.py` totals them by function and lists the floating-point
operations. The counts are exact and in units. They don't include stalls
or time in the kernel. Link the program with `-static`, so that the run
addresses match the symbols, and pass `--nm` when
`c33mmu-linux-gnu-nm` is not on the path. The
[nextpnr profile](../../rtl/boards/tang_primer_20k/README.md#nextpnr-on-the-c33)
was made this way.

## glibc's testsuite

    linux/glibc/check.sh [MAKE-ARGUMENT]...

runs `make check` in the toolchain's glibc build tree with
`linux/glibc/qemu-test-wrapper.sh` as the test wrapper. The C33 programs
run through binfmt_misc; `QEMU_C33_OPTIONS="-plugin ..."` runs each test
program under the plugin-loading qemu instead.

A full run takes 100 minutes with four jobs and gives 6,040 passes, 154
unsupported tests, 16 expected failures, 2 unexpected passes
(`elf/tst-protected1a` and `tst-protected1b`, upstream XFAILs) and 63
failures. The failures are qemu-user's limits, and the tests were run on
the kernel in wremu-kv260 (`kv260/tools/guest-run.py`):

| Tests | Under qemu-user | On the kernel |
|---|---|---|
| 18 `nptl/tst-robust*` | `set_robust_list` is not implemented: a dead owner's lock is never released | pass |
| `rt/tst-mqueue3`, `5`, `6`, `tst-bz28213` | `mq_notify` returns `ENOSYS` | pass |
| 3 `nptl/*-exited` | qemu's own threads stay in `/proc/self/task` | pass |
| 30 others: `clone2`, `clone3`, pidfd, `posix_spawn`, `getpid`, `nice`, `close_range`, `epoll`, `scm_rights`, `mremap`, `errno`, `glob`, `nftw`, `dynarray`, `asprintf`, `setgetname`, `tunables` | `clone` flags, `clone3`, pidfds, `/proc` entries and large allocations emulated in part | pass |
| 3 setuid and sgid tests, `tst-secure-getenv` | setuid programs | unsupported, as root |
| `misc/tst-pidfd` | pidfd `/proc` entries | `pidfd_send_signal` with a `siginfo_t` fails with `E2BIG`, a test bug (below) |
| `socket/tst-socket-timestamp` | | the image leaves `lo` down |
| `stdlib/test-bz22786` | | maps more than the 2 GB of user address space and writes through the null result |

In `tst-pidfd` the `siginfo_t` is a designated initializer that sets
five fields. Since GCC 15 the rest of a union is not cleared by such an
initializer, so 108 bytes of `_sifields` hold whatever was on the stack.
An `si_code` of -10 is outside the layouts of the kernel's
`known_siginfo_layout()`, and for such a code `copy_siginfo_from_user()`
returns `E2BIG` unless those bytes are zero. The same
initializer compiled with `-fzero-init-padding-bits=unions` is sent and
received on the kernel. glibc does not set that option, so the test
fails on any target where those stack bytes are not zero.

`malloc/tst-dynarray-fail-mem` checks the `mtrace` output of
`tst-dynarray-fail` and was not run on the kernel.

The tests found one bug in the port: `prctl` was a stub of
`syscalls.list`, which takes every argument from a register, but
`prctl` is variadic, and the C33 passes the anonymous arguments of a
variadic call on the stack. `sysdeps/unix/sysv/linux/c33/prctl.c` reads
them with `va_arg`, and `tst-prctl` passes under qemu and on the kernel.
`fcntl`, `ioctl`, `open` and `ptrace`, the other variadic system calls,
are C functions that use `va_arg` already.

## GCC's testsuites

    linux/gcc-test/qemu/run.sh [MAKE-TARGET]...

runs GCC's C and C++ testsuites, libstdc++'s and libatomic's in the VM's
c33mmu-linux-gnu build tree, or with `C33Q_TARGET=c33mmu-linux-musl` the
c33mmu-linux-musl tree of `linux/toolchain-mmu.sh`, with the DejaGnu board
`linux/gcc-test/qemu/c33mmu-qemu.exp`. The test programs run under the
static qemu-c33 through `qemu.sh`, which ignores SIGHUP: DejaGnu runs a
program on a pty, and a child forked by the program was killed when the
parent's exit hung up the pty, before the child wrote the profile data
(`gcov-pr86536.c`, `time-profiler-2.c`). A run without
`C33Q_RUNTESTFLAGS` is compared with `linux/gcc-test/qemu/expected`.

A full run gives 159,207 passes in the C suite, 89,487 in the C++ suite
at C++17, 17,619 in libstdc++'s and 44 in libatomic's. The one other
result, in `expected/gcc.txt`, is `infoleak-vfio_iommu_type1.c`, which
passes, and which upstream marks as an expected failure.

The musl toolchain gives 159,301 passes in the C suite, 89,271 in the C++
suite, 17,548 in libstdc++'s at C++20 and 44 in libatomic's, a 35-minute
run. `expected-musl/` lists the 23 other results by cause, each a
property of musl or of the test:

- musl lacks `__memcpy_chk` and `__cxa_thread_atexit_impl`, and
  `pthread_exit` in musl does not unwind, so the two `forced_unwind` tests
  time out.
- The musl headers redefine `NULL` in C++ (an excess warning in three
  tests), define `wchar_t` as `long` whatever `-fshort-wchar` sets, and
  define `O_ACCMODE` with `O_SEARCH`, a value the analyzer does not
  evaluate.
- In `ext/mt_allocator/deallocate_global_thread-1.cc` and `-3.cc` the
  global list is constructed before the function-local static
  `__freelist` of `mt_allocator.cc`, so at exit the destructor of
  `__freelist` deletes the thread key and frees the array of thread
  records first, and the destructor of the list then reads that array.
  glibc malloc keeps the memory mapped; mallocng unmaps it and the read
  faults.
- The strings of `20_util/hash/chi2_q_bit_flip_set.cc` come from
  `rand()`. With the musl sequence and a 32-bit hash, chi² is 336 against
  a limit of 330, and a glibc build with the musl `rand()` formula gives
  the same 336.
- In `30_threads/async/async.cc` the elapsed time is measured from a
  point taken after the deadline, so a delay between the two under load
  fails the check. The program passes alone.

What the suites found, all fixed: the linker counted the dynamic
relocations of a symbol defined in LTO IR and referenced from a regular
object as discarded, and stopped with "38 of 37 dynamic relocations
written" (`pr64076`); a data-area offset out of range was a warning and
the instruction was left unrelocated, so the program linked and read the
wrong address; complex `_Float64x` and `_Float128` values (TCmode) took 8
argument words up to `%r13`/`%r14`, which the PLT and the `__dp`
prologue overwrite, so they are passed by reference; C++ thunks had no
line information or CFI; reorg made a short jump into `.text.unlikely`
when two jumps exchanged targets (GCC `fixes/0014`) and deleted a
crossing fall-through jump (`comp-goto-1.c`); and `%r15` plus `dpoff`
reached debug information undelegitimized (`-fcompare-debug`). A nested
function with four arguments received the static chain and the fourth
argument both in `%r9`; the chain is now in `%r13`. Text relocations,
nested-function trampolines and data more than 64 MB past `__dp` failed
to compile or to link; they now link and run
(`host-tools/toolchain-c33/gcc/ABI.md`, the extended core).
