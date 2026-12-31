# SpiderMonkey on the C33

The JavaScript engine of Firefox ESR 153.9.0 as a shell for Linux on the
extended core (`c33mmu-unknown-linux-musl`, `kv260/MMU.md`). The source tree
and the patches are also those of the whole browser (`firefox/README.md`).

    fetch.sh           the Firefox source, checked against its SHA-256, into
                       work/src with patches/ applied
    build.sh VARIANT   the shell, in work/obj-VARIANT/dist/bin/js
    test.sh            Mozilla's jit-test and jstests, tests/smoke.js and
                       tests/long.js under qemu-c33 in the wr-linux VM
    guest.sh           commands with the shell on the MMU kernel in
                       wremu-kv260
    regen-patches.sh   patches/ from the changes in work/src
    cargo-checksum.py  the checksum list of a vendored crate, after a patch

The build runs on macOS. It takes clang and lld from
`host-tools/toolchain-c33/llvm/build.sh`, the sysroot
`work/llvm-sysroot-mmu` and the `c33-llvm` Rust toolchain with the
`c33mmu-unknown-linux-musl` library (`rust/README.md`). The final link of
the Rust code uses `-Clto`, which reads bitcode from that library, so it
has to be built by the current `rust/build-std.sh`.

    ./fetch.sh
    ./build.sh interp
    ./test.sh interp smoke
    ./test.sh interp jit-test --jitflags=none atomics
    ./guest.sh interp 'js /root/tests/bench.js'

## Variants

- `interp`: the interpreter in C++.
- `pbl`: the portable baseline interpreter, in C++ with inline caches.
- `jit`: the baseline interpreter, the baseline compiler, Ion, inline caches
  and regular expressions in native code.
- `jit-debug`: the same with the assertions of SpiderMonkey.

WebAssembly is not available in any of them: `interp` and `pbl` are built
without a JIT, and the `jit` variants don't have a WebAssembly compiler for
the C33.

## The port

- `patches/0001`: `c33` in the CPU tables of configure.
- `patches/0002`: 8-byte atomics through `ll.d` and `sc.d`, and the
  alignment of `malloc` where `max_align_t` has four bytes.
- `patches/0003`: the C33 in the vendored `libc` crate.
- `patches/0004`: the JIT, in `js/src/jit/c33`.

The core has to give `0x7ff8000000000000` as the NaN of an invalid
operation (`kv260/MMU.md`). `JS::Value` stores its tags in the NaNs from
`0xffffff80` in the high word, and other NaN patterns can collide with
them.

## The JIT

    ./tests/encoding.sh

compares the encodings of `jit/c33/Encoding-c33.h` with `llvm-mc`.

`r0` to `r9` are allocatable, except for `r3`, the frame pointer. `r10` to
`r14` are scratch registers of the macro assembler. `r15` is volatile, and
the trampoline that enters JIT code saves it, because C++ code uses it for
the data pointer of a module.

The JIT allocates the low lanes of SIMD registers 0 through 12 for
single and double precision. The two views alias. The macro assembler
reserves registers 13 and 14 for intermediate values and 15 for scratch
scopes. Arithmetic writes its first operand, so Ion reuses that input for
the output.

Native calls share eight argument slots between singles and doubles.
For example, a `double, int, float` signature uses `d0`, `r6` and `s1`.
Results arrive in `s0` or `d0`. C++ callees preserve `v8` through `v11`,
and the trampoline that enters JIT code saves and restores all 128 bits
of each of those registers for its C++ caller.

A value that is patched at run time is in an instruction with two `ext`
prefixes. A disabled call or jump has the opcode of `cmp`, so one byte is
written to enable it. The instruction cache is coherent (`kv260/MMU.md`).

The core loads and stores halfwords and words at any address
(`kv260/MMU.md`, section 8.2), so `Assembler::SupportsUnalignedAccesses()`
is true. `ll.w`, `sc.w`, `ll.d` and `sc.d` require an aligned address.

A branch with one prefix reaches 2 MB in either direction, and a branch with
two prefixes reaches any address. The displacement of a forward branch is
unknown when it is emitted. It has one prefix, or two in a function with
more than 16,000 bytes of bytecode or 8,000 instructions of Ion and in a
regular expression with more than 2,000 characters (`setUnlimitedBuffer()`).
Two prefixes in every forward branch cost 3 to 5% in `tests/bench.js`.
`./test.sh VARIANT long` runs functions with up to 5 MB of machine code.

In Ion, a division or remainder by a constant that is not a power of two is a
multiplication by the reciprocal. A `DataView` access is one load or store
for each word.

`tests/ion.js` prints a hash of the results of each of 1,845 small functions
over edge values. The output has to be the same with `--no-ion` and with
`--ion-eager --ion-offthread-compile=off`. The arguments `K N` run part K of
N.

`resist-fingerprinting/math-fdlibm-sincostan.js` in jit-test fails in each
variant: it asserts that the system libm and fdlibm differ, and the libm of
musl gives the results of fdlibm.

`tests/bench.js` in wremu-kv260 at 60 MHz, in milliseconds:

|            | interp | pbl  | baseline | Ion |
| ---------- | ------ | ---- | -------- | --- |
| calls      | 613    | 465  | 99       | 83  |
| integers   | 1593   | 1593 | 423      | 73  |
| doubles    | 959    | 977  | 313      | 79  |
| properties | 1138   | 1139 | 214      | 59  |
| arrays     | 4191   | 4826 | 594      | 358 |
| strings    | 187    | 191  | 79       | 72  |
| regexp     | 89     | 98   | 50       | 48  |

The baseline column is the `jit` variant with `--no-ion`. The times in the
Ion column include the compilation.

`--disable-jemalloc` selects the allocator of musl: mozjemalloc uses
adaptive mutexes, which are an extension of glibc.
