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

## KV260 MMU results

With the 140 MHz Verilator build at `9e8d8005`, 256 MiB of guest RAM
and the 240 ns DDR model, the same executable measured both the original
software and the kernel and libc at `bf7bc2a9`. Both boots used the ELF
image with a console-only inittab in the temporary copy. Starting the
desktop and network services during the first row made its times vary
from 11 to 20 ms even with the same libc.

| Guest work | Before (ms) | After (ms) | Speedup |
| --- | ---: | ---: | ---: |
| memcpy, 16 bytes | 6.327 | 4.220 | 1.50× |
| memcpy, 64 bytes | 2.816 | 1.675 | 1.68× |
| memcpy, 4096 bytes | 1.665 | 0.842 | 1.98× |
| memcpy, 4096 bytes, source offset by 1 | 2.334 | 2.075 | 1.13× |
| memmove, 4096 bytes, destination 4 bytes above source | 2.135 | 0.959 | 2.23× |
| memset, 4096 bytes | 0.591 | 0.342 | 1.73× |
| /dev/zero, 4096 bytes | 1.883 | 0.703 | 2.68× |
| Pipe round trip, 4096 bytes | 6.381 | 2.531 | 2.52× |
| BusyBox dd and md5sum, 1 MiB | 310.890 | 258.372 | 1.20× |

The last row times one shell invocation including process startup. Both
pipelines printed `b6d81b360a5672d80c27430f39153e2c`. The timer starts
after the benchmark launches, so the results exclude boot, ARM transfers
and serial command entry. They don't predict cold DDR bandwidth.

To repeat the comparison on the host, set `KERNEL` and `LIBC` to the
matching vmlinux and stripped libc.so for each run.

```sh
D=kv260/build/copy
cat >"$D/inittab" <<'END'
::sysinit:/etc/init.d/rcS
ttyEP0::respawn:-/bin/sh
::shutdown:/bin/busybox seedrng
::shutdown:/bin/umount -r /
END
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --kernel "$KERNEL" --install "$LIBC:/usr/lib/libc.so" \
    --install "$D/inittab:/etc/inittab" --install "$D/bench:/bench" \
    /bench "/bench 'dd if=/dev/zero bs=4096 count=256 | md5sum'"
```
