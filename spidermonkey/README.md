# SpiderMonkey on the C33

The JavaScript engine of Firefox ESR 153.9.0 as a shell for Linux on the
extended core (`c33mmu-unknown-linux-musl`, `kv260/MMU.md`).

    fetch.sh           the Firefox source, checked against its SHA-256, into
                       work/src with patches/ applied
    build.sh VARIANT   the shell, in work/obj-VARIANT/dist/bin/js
    test.sh            Mozilla's jit-test and jstests, and tests/smoke.js,
                       under qemu-c33 in the wr-linux VM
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

Both are built without a JIT, so WebAssembly is not available.

## The port

- `patches/0001`: `c33` in the CPU tables of configure.
- `patches/0002`: 8-byte atomics through `ll.d` and `sc.d`, and the
  alignment of `malloc` where `max_align_t` has four bytes.
- `patches/0003`: the C33 in the vendored `libc` crate.

The core has to give `0x7ff8000000000000` as the NaN of an invalid
operation (`kv260/MMU.md`). `JS::Value` stores its tags in the NaNs from
`0xffffff80` in the high word, and other NaN patterns can collide with
them.

`--disable-jemalloc` selects the allocator of musl: mozjemalloc uses
adaptive mutexes, which are an extension of glibc.
