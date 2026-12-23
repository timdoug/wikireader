# C33 copy benchmark

Build inside wr-linux with the Linux ELF toolchain. Use a dynamically
linked executable and disable compiler builtins so the same binary can
measure different libc builds.

```sh
mkdir -p kv260/build/copy
~/wr-linux/toolchain-mmu/install/bin/c33mmu-linux-musl-gcc -O2 -fno-builtin \
    -o kv260/build/copy/bench linux/musl/bench/copy-bench.c
```

On the host, boot a temporary copy of the KV260 MMU image in Verilator.

```sh
make -C kv260 linux-test
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --install kv260/build/copy/bench:/bench /bench
```

To substitute a library or kernel, add `--install path/to/libc.so:/usr/lib/libc.so`
or `--kernel path/to/vmlinux` before the command. Use a C33 MMU musl
library matching the image's ABI. The loader is a symlink to this file.

Each row reports the shortest guest monotonic time of three 128 KiB
samples after one warmup. The same buffers are reused. The pipe row
writes 128 KiB and reads it back in 4 KiB chunks, including syscall time.
The zero row reads /dev/zero. Times include loop and call overhead.
The default wremu-kv260 is useful for checking execution, but its wall
clock doesn't measure FPGA performance.

For a correctness check, build `linux/musl/tests/copy-test.c` with the
same flags and run it in place of the benchmark. It checks the returned
pointer and every byte of the buffer for lengths 0 through 131, including
overlapping moves in both directions. It needs an MMU for the guard pages.
