# C33 memory and startup benchmarks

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

## Allocator

Run the same dynamically linked [malloc-bench.c](malloc-bench.c) with
three versions of the C33 MMU loader. The first and last runs use the
same library to show how much the timings vary within a boot. Each
column includes all musl patches through the number shown.

```sh
# In wr-linux
mkdir -p kv260/build/copy
~/wr-linux/toolchain-mmu/install/bin/c33mmu-linux-musl-gcc -O2 \
    -o kv260/build/copy/malloc-bench linux/musl/bench/malloc-bench.c

# On the host with the three libraries in kv260/build/copy
# Set KERNEL, DTB and DISK to the C33 MMU guest files.
D=kv260/build/copy
make -C kv260 linux-test LINUX_CLOCK_HZ=175000000
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --mapped --write-through --core-time --kernel "$KERNEL" --dtb "$DTB" --disk "$DISK" \
    --install "$D/malloc-bench:/mall" --install "$D/0034.so:/base" \
    --install "$D/0035.so:/slots" --install "$D/0036.so:/counts" \
    "/base /mall" "/slots /mall" "/counts /mall" "/base /mall"
```

These guest times came from Verilator at 175 MHz with the core and
kernel through `74585330`. All four runs reported zero allocation failures.

| Workload (ms) | 0034 | 0035 | 0036 | 0034 repeat |
| --- | ---: | ---: | ---: | ---: |
| 100,000 replacements, 8–256 bytes | 352.9 | 337.9 | 333.6 | 352.7 |
| Grow one object to 256 KiB with `realloc` | 47.3 | 47.0 | 47.2 | 47.3 |
| Allocate 65,536 objects of 64 bytes | 123.3 | 114.8 | 114.2 | 123.8 |
| 200 allocations and frees, 64 KiB–1 MiB | 24.3 | 24.3 | 24.5 | 24.5 |
| 20,000 replacements, 1–16 KiB | 176.2 | 173.7 | 172.2 | 177.0 |

Relative to the mean of the two baseline runs, small-object churn
took 5.4% less time and the 64-byte allocations took 7.6% less.
Most of the gain came from the slot metadata changes in 0035.
Patch 0036 uses `clz.w` and `ctz.w` when the kernel advertises them.
The 64-byte workload consumed 5,468 KiB with both patches, within the
baseline range of 5,436–5,488 KiB measured through `MemFree`.

## Uncontended mutexes

Use the same dynamically linked `runtime-bench` from the MMU musl tests
with two loaders. The default mode creates and joins a thread first.
Run again with `--single` to measure a process that hasn't created a thread.

```sh
D=kv260/build/copy
A=linux/artifacts/kv260-mmu
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --install "$A/musl-tests/runtime-bench:/rt" \
    --install "$D/old.so:/old" --install "$D/new.so:/new" \
    "/old /rt" "/new /rt" "/new /rt --single" "/old /rt --single"
```

At 190 MHz with 128 KiB of L1 in Verilator, musl patch 0030 cut the
mean time per private normal lock and unlock from 602 to 479 ns after
thread creation and from 595 to 488 ns in single-threaded mode. Each
measurement covers 10,000 pairs. The C33 MMU path uses acquire on lock
and release on unlock, saving a fence on each operation.

## Process startup

`startup-bench.c` runs the same seven programs under each named musl
loader. It times `posix_spawn` through `waitpid`, including relocation and
exit. Each program gets one untimed warmup. BusyBox runs `true` and the
others print their version to `/dev/null`. The test runs the XTerm binary
directly so its wrapper can't select a different loader.

Build the driver in wr-linux and save the two stripped C33 Linux ELF
libraries as `old.so` and `new.so` in `kv260/build/copy`.

```sh
mkdir -p kv260/build/copy
~/wr-linux/toolchain-mmu/install/bin/c33mmu-linux-musl-gcc -O2 \
    linux/musl/bench/startup-bench.c -o kv260/build/copy/startup
```

On the host, use a KV260 MMU disk with the desktop and assembler installed.
Run a second time with the loader names reversed.

```sh
D=kv260/build/copy
make -C kv260 linux-test
printf '%s\n' '::sysinit:/etc/init.d/rcS' 'ttyEP0::respawn:-/bin/sh' >"$D/inittab"
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --mapped --write-through --core-time --fast-poweroff --timeout 5400 \
    --install "$D/inittab:/etc/inittab" \
    --install "$D/startup:/startup" --install "$D/old.so:/old" \
    --install "$D/new.so:/new" "/startup 2 /old /new"
```

The temporary inittab keeps the desktop and background services from
starting during the measurements. The first three comparisons predate
the addition of Dillo to the test.

These are mean milliseconds per process in Verilator at 190 MHz with
128 KiB of L1, two timed launches per order. The kernel, executable files
and libraries on disk were the same in both runs. The two loaders differ
by musl patch 0029.

| Program | Before | After |
| --- | ---: | ---: |
| BusyBox | 5.21 | 5.11 |
| GNU assembler | 6.26 | 6.29 |
| fc-list | 10.53 | 10.23 |
| XTerm | 59.42 | 52.31 |
| Fluxbox | 90.75 | 70.92 |
| Xorg | 30.63 | 30.22 |
| Sum | 202.80 | 175.08 |

The C33 ELF loader checks the GNU hash bloom filter in the loop over
libraries. While processing a large relocation table at startup it caches
up to 2,048 symbol resolutions in a temporary 24 KiB mapping. It frees
that mapping before the next table. If allocation fails, the original
32-entry cache still works.

To measure the linker's effect, run the driver with the same loader on
each disk. Relink both the applications and their shared libraries. The
C33 Linux ELF linker now groups independent `R_C33_32` relocations by
symbol. For example, libXt's 1,533 references went from 1,133 runs to
104. The loader resolves the first entry of each run and applies the
remaining addends directly.

In a separate comparison with paired fetch at 190 MHz and 128 KiB of L1,
the two disks differed only in relocation order. The kernel mapped up to
four cached pages per executable fault. With one warmup and two timed
launches, XTerm went from 49.75 to 47.76 ms and Fluxbox from 68.36 to
67.16 ms. The other four programs each changed by less than 1%. The sum
of all six mean times fell from 164.90 to 161.73 ms.

Patch 0031 gives ordinary C33 ELF PLT entries a separate relocation
loop. It still resolves functions eagerly. Local symbols, unresolved
imports and other relocation types fall back to the general loop.
The `origin` tests load a DSO with both a resolved function and an
absent weak import under each form of the library search path.

The following comparison used the same disk with grouped relocations,
the adaptive kernel below and paired fetch at 190 MHz in Verilator.
Each loader ran twice in each order, with a warmup per program.
Times are mean milliseconds per process.

| Program | Before | With patch 0031 |
| --- | ---: | ---: |
| BusyBox | 4.26 | 4.16 |
| GNU assembler | 5.51 | 5.41 |
| fc-list | 9.58 | 9.20 |
| XTerm | 48.05 | 46.52 |
| Fluxbox | 67.72 | 66.21 |
| Xorg | 27.94 | 27.38 |
| Sum before rounding | 163.07 | 158.88 |

### Starting the library search later

Patch 0032 indexes the first 13 to 64 objects in the global search
order that use GNU hash tables. The loader builds a temporary index
only if at least 13 consecutive objects starting at the executable
qualify. A slot records the earliest library that could contain the
name. Collisions can make the search start earlier. The usual name,
version and binding checks still apply. The index occupies 36 KiB
including page rounding. The loader releases it before constructors
and falls back to the ordinary search if allocation fails.

Here are the means in ms per launch on the 190 MHz RTL model with
256 MiB of mapped RAM. We compared the original, a 32 KiB table and
a 16 KiB table in that order and in reverse, with two timed launches
per order. The smaller table took 74.58 ms for Dillo and 191.00 ms in
total. We kept the 32 KiB table.

| Program | Before | With patch 0032 |
| --- | ---: | ---: |
| BusyBox | 3.66 | 3.67 |
| GNU assembler | 4.61 | 4.62 |
| fc-list | 7.86 | 7.86 |
| XTerm | 37.21 | 32.43 |
| Fluxbox | 52.55 | 46.11 |
| Xorg | 20.81 | 20.59 |
| Dillo | 79.60 | 71.53 |
| Sum before rounding | 206.30 | 186.81 |

Patch 0033 reuses the GNU name hashes already present in these
indexed libraries. A chain entry contains 31 hash bits plus an
end-of-bucket flag. When the referring object exports the symbol,
the loader can recover the remaining bit from the bucket number.
It still looks for earlier definitions in the usual order. If the
lookup returns the original name pointer, comparison ends immediately.

The following comparison starts with patch 0032. Both runs used
the 175 MHz RTL at `8e23903b`, kernel `8fc6f7d9`, 256 MiB of mapped
RAM and the same desktop disk. Each entry averages two timed launches
in each loader order after a warmup. These times include process
creation, relocation and exit. The programs don't open windows.

| Program | Before (ms) | With patch 0033 (ms) |
| --- | ---: | ---: |
| BusyBox | 3.343 | 3.313 |
| GNU assembler | 4.184 | 4.184 |
| fc-list | 6.975 | 6.865 |
| XTerm | 28.717 | 26.809 |
| Fluxbox | 40.781 | 31.495 |
| Xorg | 18.761 | 18.418 |
| Dillo | 64.510 | 53.775 |
| Sum before rounding | 167.271 | 144.860 |

Patch 0034 can resolve a relocation directly when the referring
library exports the symbol and the startup index points to that
library first. It checks earlier entries in the same GNU bucket
for possible duplicates. Collisions, interposition, private scopes
and long chains still take the normal lookup path.

The following runs use the same launch protocol, with four timed
launches per loader on the 175 MHz RTL model at `c3302d40`. Compare
within this table because the guest and core have both changed since
the previous measurement. Fluxbox, XTerm and Dillo account for most
of the 3.8% reduction. BusyBox and Xorg each took about 0.02 ms longer.

| Program | Through 0033 (ms) | Through 0034 (ms) |
| --- | ---: | ---: |
| BusyBox | 3.214 | 3.233 |
| GNU assembler | 4.170 | 4.114 |
| fc-list | 6.707 | 6.578 |
| XTerm | 25.759 | 24.280 |
| Fluxbox | 30.281 | 28.120 |
| Xorg | 17.225 | 17.243 |
| Dillo | 50.544 | 49.143 |
| Sum before rounding | 137.901 | 132.712 |

To test search order separately, build the client and its 67 libraries
in the build VM. Use `CC=c33mmu-linux-musl-gcc` with the compiler on
your path. The guest checks colliding names, interposition, weak
imports, thread-local data, a private `dlopen` and a SysV-only library
in the middle of the search. Library 14 checks interposed calls and
data relocations for names with adjacent and identical GNU hashes.
Expect four passes per loader.

```sh
# Build in the VM.
linux/musl/bench/scope.sh kv260/build/copy/scope

# On the host, with the two loaders and inittab from the startup test.
D=kv260/build/copy
kv260/tools/guest-run.py --ram 256 --core-time --fast-poweroff \
    --install "$D/inittab:/etc/inittab" --install "$D/scope:/scope" \
    --install "$D/old.so:/old" --install "$D/new.so:/new" \
    "sh /scope/check /old && sh /scope/check /new"
```

## Mapping executable pages

Build `map-bench.c` in wr-linux with the same compiler as the startup
driver. The program reads one byte every 1, 4 or 16 pages in fresh
readable and executable mappings of the same file. It checks that
both mappings return the same data. Each row reports the fastest of
three scans after a warmup and the minor faults during that scan.
Mapping and unmapping are outside the timed region.

```sh
python3 kv260/tools/guest-run.py --ram 256 --emulator kv260/build/linux-test \
    --kernel path/to/vmlinux --install kv260/build/copy/map-bench:/map \
    "/map /usr/bin/Xorg"
```

Kernel patch 0052 lets C33 map up to four cached pages around a
fault in an executable mapping. When the next fault follows that
window, C33 goes back to the configured limit, normally 16 pages.
An explicit sequential access hint keeps the full window.

| Xorg scan, stride in pages | Before (ms) | Adaptive (ms) |
| --- | ---: | ---: |
| Readable, 1 | 1.603 | 1.607 |
| Executable, 1 | 1.599 | 1.588 |
| Readable, 4 | 1.489 | 1.494 |
| Executable, 4 | 1.488 | 1.485 |
| Readable, 16 | 1.462 | 1.466 |
| Executable, 16 | 1.461 | 0.597 |

Both kernels took 26 minor faults per scan. The sparse scan saved
work by installing fewer unused page table entries. In this comparison
with scalar fetch at 190 MHz and 128 KiB of L1 in Verilator, the mean
time to spawn and wait for `/bin/true` over 32 launches fell from
4.91 to 4.77 ms. The six warm startup times summed to 177.13 and
173.23 ms respectively, with one timed launch per program.

### Cold file faults

Patch 0055 limits synchronous read-ahead at ordinary C33 file faults
to 128 KiB. This controls how much data enters the page cache. Patch
0052 controls how many cached pages acquire page table entries. Smaller
read-ahead settings, explicit sequential advice and ordinary `read`
calls keep their existing behavior.

These two kernels ran with the same desktop disk on the 175 MHz
Verilator model at `8e23903b` with 256 MiB mapped RAM. After booting
to a shell, run `dillo --version` twice, sampling `/sys/block/vda/stat`
before and after each run. On a fresh boot, time two passes of
`dd if=/usr/lib/libcrypto.so.3 of=/dev/null bs=65536` separately.

| Guest measurement | Default (8 MiB) | 128 KiB fault limit |
| --- | ---: | ---: |
| Cold Dillo, KiB read | 11,208 | 7,300 |
| Cold Dillo, read requests | 45 | 112 |
| Cold Dillo, clocks | 20,465,280 | 19,192,561 |
| Warm Dillo, clocks | 13,100,043 | 13,102,496 |
| Cold sequential read, clocks | 6,510,915 | 6,491,943 |
| Warm sequential read, clocks | 4,387,775 | 4,388,273 |

The smaller window trades more requests for fewer bytes. The model
doesn't reproduce physical storage latency. Check that tradeoff again
on the board.

## User and kernel copies

Pass `"/bench --usercopy"` as the guest command to time each direction
of a copy through the page cache. The benchmark uses a temporary file
in `/tmp`, varies the file and user buffer offsets independently and
checks the data and both sides of the read buffer after each batch.
Each result is the best of three batches after one warmup. A batch
transfers 32 KiB in each direction. Run `/bench` for the pipe test,
which measures 32 write/read pairs of 4096 bytes each.

The same 190 MHz Verilated machine with a 128 KiB L1 ran the same ELF
binary and musl library with two kernels. Both reported the same CPU
features. Only the second kernel used `copyu.w` for its memory and
user copies. Times below are guest microseconds per batch.

| 4096-byte transfers | User offset | File offset | Before | With copyu.w |
| --- | ---: | ---: | ---: | ---: |
| pread | 0 | 0 | 128.1 | 128.1 |
| pwrite | 0 | 0 | 152.5 | 152.4 |
| pread | 1 | 0 | 267.9 | 152.1 |
| pwrite | 1 | 0 | 290.7 | 171.3 |
| pread | 0 | 1 | 300.5 | 183.8 |
| pwrite | 0 | 1 | 331.3 | 217.1 |
| pread | 15 | 7 | 226.9 | 183.9 |
| pwrite | 15 | 7 | 260.4 | 216.6 |
| pipe round trips | 0 | — | 743.0 | 753.8 |
| pipe round trips | 1 | — | 1849.1 | 929.8 |

The aligned pipe case was 1.5% slower in this comparison. The benefit
also depends on size. With a one-byte user offset and 128-byte calls,
pread took 2.81 ms before and 2.75 ms after, and pwrite took 3.86 ms
before and 3.64 ms after.

### Longer groups of line operations in the kernel

The next comparison uses the split 128 KiB instruction and data caches
at `adbc4c86`, with Verilator simulating a fixed 190 MHz. Both kernels
can use `copyu.w`. Only the kernel changed between runs. The new code
jumps into a group of 32 line operations, so even partial groups share
the same loop. Times are guest microseconds per batch.

| 4096-byte transfers | Calls | Before | 32-line groups |
| --- | ---: | ---: | ---: |
| /dev/zero | 32 | 167.98 | 149.90 |
| Pipe round trips | 32 | 554.57 | 523.67 |
| Pipe round trips, user +1 | 32 | 638.70 | 540.95 |
| pread, user +1, file +0 | 8 | 102.13 | 90.62 |
| pwrite, user +1, file +0 | 8 | 127.47 | 116.07 |

Small calls got slightly slower. With the same one-byte user offset,
256 calls of 128 bytes took 2.080 ms before and 2.113 ms after for
pread, and 2.834 ms before and 2.849 ms after for pwrite.

## Comparisons

Build `compare-bench.c` the same way. It compares equal buffers, totaling
64 KiB per sample. The two string rows use different pointer alignments
and also read the terminating NUL. Build `../tests/compare-test.c` with
the same flags to check differences, short lengths, byte ordering,
collation in C and C.UTF-8, and inaccessible pages at buffer ends.

With the same 160 MHz KV260 RTL model at `76236a3c` and the same executable,
switching from musl's generic C routines to the C33 routines gave these
best guest times in milliseconds after warmup.

| Comparison | Bytes per call | Generic | C33 |
| --- | ---: | ---: | ---: |
| memcmp | 4 | 9.284 | 5.535 |
| memcmp | 4096 | 5.743 | 1.034 |
| memcmp, second pointer +1 | 4096 | 5.743 | 3.695 |
| strcmp | 4 | 9.078 | 7.378 |
| strcoll | 4 | 13.789 | 7.992 |
| strcmp | 4096 | 4.515 | 3.695 |

Sorting 13,054 lines from `strings` on the 140 MHz system's BusyBox and
piping the result into `cksum` took 1118 ms with generic comparisons and
937 ms with the C33 code. Both printed `2477656013 107496`.

On the 190 MHz board at `94a439aa`, the following times are medians
of four runs per library with the same `compare-bench` executable.
Each row compares 64 KiB in total. The two libraries were run in
ABBA then BAAB order, invoked as loaders from tmpfs.

| Bytes per call | Aligned, before | Aligned, after | Second pointer +1, before | Second pointer +1, after |
| ---: | ---: | ---: | ---: | ---: |
| 4 | 3.798 ms | 3.798 ms | 5.091 ms | 4.574 ms |
| 128 | 0.796 ms | 0.548 ms | 2.502 ms | 0.914 ms |
| 4096 | 0.697 ms | 0.439 ms | 2.421 ms | 0.660 ms |

The aligned loop compares four words per iteration. For different
alignments, `memcmp` compares at least four bytes before rounding
the second pointer down, then uses `align1`, `align2` or `align3` to
reconstruct two words at a time. It checks the remaining count before
loading the last carry word. Early in loader startup and on CPUs without
the alignment instructions, the byte loop handles this case.

`compare-test` places each operand against an inaccessible page with
all four relative alignments, varying the last mismatching byte and
checking the equal prefix. The board passed the hardware path, the
zero-capability fallback and the comparison loop built without the
MMU extensions.

### Conflicts between hot pages

Build `tlb-bench.c` in place of `copy-bench.c` above. It aligns a base
address to 32 MiB in an anonymous mapping and touches only the pages
being compared. Each row times 16 equal 4 KiB comparisons, discards a
warmup, takes the best of three and checks both orders of a mismatch at
the last byte. The offsets select specific collisions in the translation
caches. The program needs 64 MiB of virtual address space.

These are guest microseconds in 190 MHz Verilator Linux with 256 MiB,
scattered backing and write-through scanout. All three runs used the
same kernel, musl and benchmark binary. The first two columns of times
use direct-mapped shared page banks. The last uses two 4 KiB entries
per set and keeps the original 32 large-page entries.

| Offset | 32 sets | 64 sets | 32 sets × 2 ways |
|---:|---:|---:|---:|
| 0x00001000 | 352 | 353 | 352 |
| 0x00040000 | 524 | 525 | 525 |
| 0x00100000 | 355 | 352 | 352 |
| 0x00108000 | 1387 | 524 | 525 |
| 0x00210000 | 1391 | 525 | 525 |
| 0x00318000 | 1387 | 524 | 525 |
| 0x01000000 | 355 | 352 | 352 |
| 0x01082000 | 525 | 1387 | 525 |

At 0x40000 the loads alternate in one micro-TLB entry but hit the
shared TLB. Colliding in both levels forces repeated page walks.
Increasing the direct-mapped bank size moves the conflict to a different
offset. Associativity lets both pages stay in the shared cache. This
test isolates that case and doesn't predict an average desktop speedup.

The newer 175 MHz KV260 configuration keeps separate direct-mapped
64-entry load and store banks. Folding all the virtual page bits into
the load index avoids conflicts at all eight spacings tested here. These times
are guest microseconds in Verilator on the same 256 MiB Linux image
with the same `tlb-bench` binary. The earlier index in `2b5b8c9a`
already grouped kernel direct-map accesses by 4 MiB leaves.

| Offset | `2b5b8c9a` | Revised index |
|---:|---:|---:|
| 0x00001000 | 357 | 357 |
| 0x00040000 | 732 | 357 |
| 0x00100000 | 357 | 357 |
| 0x00108000 | 732 | 357 |
| 0x00210000 | 732 | 357 |
| 0x00318000 | 732 | 357 |
| 0x01000000 | 1669 | 358 |
| 0x01082000 | 357 | 357 |

## String searches

Build `search-bench.c` and `../tests/search-test.c` with the same flags.
Each benchmark row searches 32 KiB per sample, one byte past an aligned
address. The target is the final character before NUL. The guard-page
test covers early terminators, high bytes, repeated matches and lengths
ending immediately before an inaccessible page.

These times in milliseconds are the best of three samples after warmup
on the same 175 MHz Verilator model with a 128 KiB L1. Both shared
libraries use the same C33 copy and comparison routines. The search
changes apply to older CPUs as well.

| Function | Bytes per call | Generic | C33 |
| --- | ---: | ---: | ---: |
| strchrnul | 8 | 3.539 | 2.064 |
| strchrnul | 4096 | 1.040 | 0.713 |
| strchr | 8 | 3.890 | 2.158 |
| strchr | 4096 | 1.041 | 0.713 |
| memchr | 8 | 3.188 | 2.322 |
| memchr | 4096 | 0.899 | 0.524 |
| strlen | 8 | 2.462 | 2.205 |
| strlen | 4096 | 0.618 | 0.384 |

Invoking each loader directly on the same BusyBox, `grep -cF lib` over
the 13,054-line input above went from 53.39 to 44.46 ms. Both printed
`4`. The search for a newline or a NUL accounted for most of the savings.

## Copies

Each row reports the shortest guest monotonic time of three 128 KiB
samples after one warmup. The same buffers are reused. Each pipe row
writes 128 KiB and reads it back in 4 KiB chunks, including syscall time.
The second uses buffers one byte past a word boundary for both syscalls.
Each checks the final buffer outside the timed loop.
The zero row reads /dev/zero. Times include loop and call overhead.
The default wremu-kv260 is useful for checking execution, but its wall
clock doesn't measure FPGA performance.

Build `vm-bench.c` with the same flags to measure the MMU kernel's
page clearing and copying. It writes one byte per page of a fresh 1 MiB
anonymous mapping, then forks and times the child's first write to each
shared page. The child checks that the other end of each page survived,
and the parent verifies that its mapping stayed private. The times exclude
the fork and checks and use the same warmup and sample counts.

For a correctness check, build `linux/musl/tests/copy-test.c` with the
same flags and run it in place of the benchmark. It checks the returned
pointer and every byte of the buffer for lengths 0 through 131, including
overlapping moves in both directions. It also moves nearly a page at
distances of 1 through 17 bytes between guard pages, which need an MMU.

## Matching copy offsets

Build `line-bench.c` with the same flags. It checks the returned pointer,
the result of all four samples and the surrounding bytes. Each sample
copies 128 KiB in repeated calls or a single MiB in one call. For
`memcpy`, gap is the extra source offset. For `memmove`, the destination
is gap bytes above the source. Repeated moves reuse the shifted contents.

These are the best of three guest times in microseconds after warmup
on the 180 MHz Verilator model at `9cba76aa` with a 128 KiB L1 and
the kernel at `21ddf670`. Only the musl shared object changed. The
baseline uses the word loop at `14a0ecc1`.

| Operation | Bytes per call | Destination offset | Gap | Before | With copy.w |
| --- | ---: | ---: | ---: | ---: | ---: |
| memcpy | 16 | 0 | 0 | 2007 | 2007 |
| memcpy | 64 | 0 | 0 | 1017 | 903 |
| memcpy | 128 | 0 | 0 | 727 | 630 |
| memcpy | 256 | 0 | 0 | 582 | 371 |
| memcpy | 4096 | 0 | 0 | 446 | 161 |
| memcpy | 4096 | 1 | 0 | 457 | 180 |
| memcpy | 4096 | 0 | 4 | 446 | 447 |
| memcpy | 4096 | 0 | 1 | 702 | 703 |
| memcpy | 1048576 | 0 | 0 | 4229 | 2330 |
| memmove | 256 | 0 | 16 | 772 | 411 |
| memmove | 4096 | 0 | 16 | 607 | 166 |
| memmove | 4096 | 0 | 4 | 607 | 549 |
| memmove | 4096 | 0 | 1 | 885 | 886 |
| memmove | 1048576 | 0 | 16 | 5881 | 2343 |

The line instruction requires equal source and destination offsets
modulo 16. The code peels the first or last few bytes to align them.
Short forward copies skip the feature lookup. On a 185 MHz model
without `copy.w`, the extra check and dispatch raised the 128-byte
copy time from 707 to 824–879 microseconds across two runs with
opposite loader order. The 4096-byte time rose from 434 to 437–439.

## Different copy offsets

The MMU routines check `HWCAP_C33_COPYU` before using `copyu.w` to
copy a full line from an arbitrary source. A backward move reads both
fragments before overwriting either one. For a byte-misaligned source
the loop starts at 64 bytes if the destination is already line aligned.
Otherwise it waits until 128 bytes to pay for the alignment work. Short
copies and the dynamic loader before it reads `AT_HWCAP` retain the
ordinary word, shift and byte paths.

These are guest microseconds on the KV260 Verilator model at
`0a429e6d`, with a 128 KiB L1 and a simulated 190 MHz clock. This
configuration didn't meet FPGA timing. Both libraries ran in a single
boot with the same kernel and benchmark binaries. The baseline library
is from `2a1fcadc`. For `line-bench` the destination was page aligned
and each row covers 32 calls of 4096 bytes. For `stream-bench` each
row covers one 1 MiB call. The overlapping stream moves the destination
one byte above the page-aligned source.

| Test | Operation | Gap | Before | With copyu.w |
| --- | --- | ---: | ---: | ---: |
| Lines | memcpy | 0 | 152 | 153 |
| Lines | memcpy | 4 | 424 | 197 |
| Lines | memcpy | 1 | 666 | 200 |
| Lines | memmove | 16 | 157 | 158 |
| Lines | memmove | 4 | 521 | 202 |
| Lines | memmove | 1 | 839 | 202 |
| Stream | memcpy | 0 | 2540 | 2544 |
| Stream | memcpy | 1 | 6264 | 2852 |
| Stream | memmove | 1 | 10913 | 5635 |

The extra dispatch can cost a few cycles near the cutoff. In a
separate sweep, 128-byte forward copies with the destination four
bytes into a line and a one-byte gap took about 7% longer.

## Repeated fills

Build `fill-bench.c` with the same flags. Each size through 4096 bytes
totals 128 KiB of stores to the same buffer. The streaming test fills a
whole MiB once per sample. The benchmark checks both neighboring bytes,
the entire filled range and the return pointer. It reports the best of
three samples after warmup. Use `../tests/copy-test.c` for guard pages,
negative and truncated fill values, and each offset within a line.

These are guest microseconds on the same 185 MHz Verilator configuration
at `82201f27` with a 128 KiB L1. Only the musl shared object changed.
The clock here is a simulation parameter.

| Bytes per call | Destination offset | Word stores | With fill.w |
| --- | --- | ---: | ---: |
| 64 | 0 | 834 | 724 |
| 128 | 0 | 524 | 497 |
| 256 | 0 | 369 | 295 |
| 4096 | 0 | 224 | 125 |
| 4096 | 1 | 239 | 116 |
| 1048576 | 0 | 1696 | 733 |

The 64-byte case skips the feature lookup. Larger calls use the
`AT_HWCAP` bit for `fill.w`. On the earlier core without this feature,
the check costs about 12 clocks per call. The aligned 128-byte and
256-byte samples took 591 and 403 microseconds on that model. The
1 MiB time stayed at 1696 microseconds.

### Entering a group of 32 fills

At `115b118a`, the KV260 model has separate 128 KiB L1 caches and can
sustain a full-line store each clock on a hot buffer. The old loop tests
for completion every four lines. The new loop tests every 32 lines.
A PC-relative jump enters partway through the first group so the loop
can finish with fewer than 16 bytes left. The routine grows from 260
to 310 bytes and still checks `HWCAP_C33_FILL` before using the opcode.

These are guest microseconds in Verilator with the clock parameter set
to 190 MHz, 256 MiB of mapped RAM and write-through scanout. Both
shared loaders ran the same `fill-bench` binary built with
`-O2 -fno-builtin`, using the same kernel and disk.

| Bytes per call | Offset | Four lines | 32 lines |
| ---: | ---: | ---: | ---: |
| 64 | 0 | 552.7 | 552.7 |
| 128 | 0 | 364.0 | 369.4 |
| 256 | 0 | 205.1 | 207.7 |
| 4096 | 0 | 66.1 | 57.7 |
| 64 | 1 | 994.6 | 1005.4 |
| 128 | 1 | 622.7 | 547.2 |
| 256 | 1 | 345.2 | 296.6 |
| 4096 | 1 | 74.9 | 63.2 |
| 1048576 | 0 | 442.6 | 367.4 |

Some short calls took one extra cycle each. In a second run the aligned
64–256 byte results were level. Both runs cut the time to fill 1 MiB by
17%. The separate zero-fill case in `stream-bench` went from 443.1 to
368.7 microseconds. The guard-page test covers every jump destination,
including a final full group ending at an inaccessible page.

## Streaming transfers

Build `stream-bench.c` with the same compiler flags and run it as a
separate command. The 128 KiB source and destination exceed the 64 KiB
L1 but fit together in L2. Two 1 MiB buffers exceed both caches. Each row
times a single call, taking the shortest of three samples after a warmup.
The guest checks the result after timing. The backward move restores its
source before each sample, so the most recently written end of the buffer
can still be hot. Neither test flushes caches between samples.

| Verilator at 140 MHz, 1 MiB per call | Original (ms) | Revised (ms) |
| --- | ---: | ---: |
| memcpy | 22.895 | 10.276 |
| memcpy, source offset by 1 | 32.568 | 27.528 |
| memmove, destination 1 byte above source | 59.488 | 26.029 |
| memset, zero | 2.621 | 2.245 |

The original system used the RTL and shared libc at `86856c4c`. The
revision used RTL at `543175cc` and the `c7708fef` libc, with the original
kernel and the same benchmark executable. Both used 256 MiB guest RAM,
the console-only inittab below and 240 ns modeled DDR reads. These are
guest monotonic times in simulation. The DDR model accepts independent
write address and data beats with periodic stalls and acknowledges writes
after four clocks. Actual PS DDR write throughput can differ.

## Copying window rows

Build `rows-bench.c` with the same `-O2 -fno-builtin` flags. It models
two RGB565 transfers for a 940 × 620 window. Each row goes from a packed
client into a frame with a one-pixel border on each side, then from the
frame to x = 41 in a 1024-pixel row. The pitches are 1880, 1884 and
2048 bytes. This changes the relative alignment on successive rows
and exercises 1240 short `memcpy` calls per update.

After a warmup it reports the median of seven samples for each pass
and for the combined time. It changes a pixel before each sample and
checks both copies, the border and the untouched margins at the end.
All three buffers are ordinary RAM. The test isolates the copy cost
from X requests, scanout and display refresh.

With the 190 MHz pixel build at `4e3b168b` and the desktop running,
three invocations on the KV260 took 8.030, 7.546 and 7.863 ms for both
passes. The sums of the individual medians can differ from the median
of the combined times.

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

## KV260 hardware

Both runs used the board's 256 MiB guest configuration, the same
dynamically linked benchmark and a temporary copy of the board's disk
with the console-only inittab above. The 130 MHz column is the previous
installed system. The 140 MHz column includes the new fabric, 128-bit
ARM window copies, kernel user-copy loops and shared musl library.
These numbers measure the combined effect. The Verilator comparison
above holds the fabric and clock constant.

| Guest work | 130 MHz (ms) | 140 MHz (ms) | Speedup |
| --- | ---: | ---: | ---: |
| memcpy, 16 bytes | 6.813 | 4.220 | 1.61× |
| memcpy, 64 bytes | 3.032 | 1.674 | 1.81× |
| memcpy, 4096 bytes | 1.792 | 0.839 | 2.13× |
| memcpy, 4096 bytes, source offset by 1 | 2.512 | 2.072 | 1.21× |
| memmove, 4096 bytes, destination 4 bytes above source | 2.298 | 0.957 | 2.40× |
| memset, 4096 bytes | 0.636 | 0.342 | 1.86× |
| /dev/zero, 4096 bytes | 2.028 | 0.706 | 2.87× |
| Pipe round trip, 4096 bytes | 7.050 | 2.399 | 2.94× |
| BusyBox dd and md5sum, 1 MiB | 328.319 | 255.769 | 1.28× |

The first eight rows use the second invocation in each boot. The pipe
took 7.076 ms and 2.643 ms on the first invocation. Both MD5 runs printed
`b6d81b360a5672d80c27430f39153e2c` and both guests powered off with zero
AXI errors. The optimized system also passed the guard-page copy test
and all 45 MMU checks.

To repeat on the board, stop the normal guest service first. Leave the
fabric loaded. Set `A` to the directory containing vmlinux, kv260.dtb,
linux.img, the console-only inittab and the benchmark executable.
The board needs Python 3 and e2fsprogs. Restart the normal service
after the benchmark exits.

```sh
sudo python3 kv260/tools/guest-run.py --emulator /usr/local/bin/c33-linuxd \
    --kernel "$A/vmlinux" --dtb "$A/kv260.dtb" --disk "$A/linux.img" \
    --install "$A/inittab:/etc/inittab" --install "$A/copy-bench:/bench" \
    /bench /bench "/bench 'dd if=/dev/zero bs=4096 count=256 | md5sum'"
```

### From 140 to 190 MHz

We reran the installed 140 MHz system immediately before upgrading the
same KV260 to the 190 MHz fabric at `920a4dd2`. Each boot used 256 MiB
of guest RAM, a console-only copy of the board's disk, the same benchmark
executables and identical input files. The new system includes a 128 KiB
L1, wider ARM transfers, kernel and musl changes, rebuilt programs and
Xorg's tile optimization. The ratios measure the whole upgrade.

| Guest work | 140 MHz (ms) | 190 MHz (ms) | Speedup |
| --- | ---: | ---: | ---: |
| memcpy, 32 × 4 KiB | 0.839 | 0.117 | 7.16× |
| memcpy, 32 × 4 KiB, source +1 | 2.072 | 0.164 | 12.62× |
| memcpy, 1 MiB | 22.602 | 2.447 | 9.24× |
| memcpy, 1 MiB, source +1 | 32.164 | 2.590 | 12.42× |
| memmove, 1 MiB, destination +1 | 59.463 | 5.141 | 11.57× |
| memset, 1 MiB | 2.685 | 0.702 | 3.82× |
| Direct write, 16 × 64 KiB | 36.290 | 17.725 | 2.05× |
| Direct read, 16 × 64 KiB | 16.185 | 6.806 | 2.38× |
| dd and md5sum, 1 MiB | 263.983 | 102.818 | 2.57× |
| gzip -dc and cksum | 162.096 | 69.574 | 2.33× |
| wc -l | 115.913 | 20.385 | 5.69× |
| strings, sort and cksum | 2585.090 | 126.576 | 20.42× |
| xterm version command | 134.771 | 45.919 | 2.93× |
| fluxbox version command | 189.581 | 65.955 | 2.87× |
| Xorg version command | 83.196 | 27.132 | 3.07× |
| X11 tile fill, 1024×768 | 145.211 | 5.494 | 26.43× |

The first two rows use the second invocation of the same `copy-bench`
as the earlier board comparison. The 1 MiB memory rows time a single
operation with `stream-bench`. Copy, disk and tile tests report the best
of three measurements after warmup. The version commands use
`startup-bench 2 /usr/lib/libc.so` and average two launches after warmup.
They include process creation, relocation and exit. The X11 row times
the fill and `XSync` inside `startx /tile`, excluding server startup and
pixel verification.

The four shell pipelines ran once per boot with the following arguments.
`/ref-busybox` was a fixed executable on both images. We saved its
printable strings as `/lines` and a compressed copy as `/test.gz`.

```sh
/bench 'dd if=/dev/zero bs=4096 count=256 | md5sum'
/bench 'gzip -dc /test.gz | cksum'
/bench 'wc -l /lines'
/bench 'strings /ref-busybox | sort | cksum'
```

The MD5 matched the previous comparison. Both guests printed
`652085617 107496` after decompression, counted 13,054 lines and printed
`2477656013 107496` after sorting. Both powered off with zero AXI errors.
Separate 190 MHz boots passed the guard-page copy test, all 65 MMU
checks and the musl regression tests with `--no-compilers`.

### 2 MiB L2 and read ahead

These are KV260 board times with the same 190 MHz clock, 128 KiB L1,
3 GiB guest and ARM DMA driver on both builds. Each column uses one
run of the same stream and direct scanout programs on a copy of the
same console image. The final column repeats them after a fresh boot.

| Operation | 1 MiB L2 | 2 MiB with read ahead | Repeat |
| --- | ---: | ---: | ---: |
| 1 MiB memcpy | 2.431 ms | 1.902 ms | 1.902 ms |
| 1 MiB memcpy +1 | 2.556 ms | 1.989 ms | 1.989 ms |
| 1 MiB memmove +1 | 5.090 ms | 2.326 ms | 2.330 ms |
| 1 MiB memset | 0.702 ms | 0.702 ms | 0.702 ms |
| Direct 1024×768 | 7.789 ms | 3.422 ms | 3.411 ms |
| Direct 940×620, x=40 | 5.753 ms | 2.691 ms | 2.687 ms |
| Direct 940×620, x=41 | 6.200 ms | 3.135 ms | 3.119 ms |

The overlapping move and the 1.5 MiB source pixmap both fit the
larger cache. The 1024×768 tile fill stayed near 5.36 ms. The board
also passed the guard-page copy, MMU and musl tests, a 1,152 MiB tmpfs
test spanning both memory zones and the 2,944 MiB page test.

### Overlapping L1 refills

On the 190 MHz KV260, with the 2 MiB L2, paired prefixes across fetch
boundaries and the same Linux image, these are the ranges from two
runs of each board build. The direct presents use RGB565.

| Operation | Before | With a data lookup during refill |
| --- | ---: | ---: |
| 1 MiB memcpy | 1.902 ms | 1.859 ms |
| 1 MiB memcpy+1 | 1.989 ms | 1.881 ms |
| 1 MiB memmove+1 | 2.303–2.315 ms | 1.983–1.989 ms |
| 1 MiB memset | 0.702 ms | 0.702 ms |
| Direct 1024×768 | 3.370–3.403 ms | 3.301–3.322 ms |
| Direct 940×620, x=40 | 2.644–2.648 ms | 2.576–2.588 ms |
| Direct 940×620, x=41 | 3.061–3.065 ms | 2.927–2.934 ms |

In separate 256 MiB Verilator boots the same change took the three
copies from 1.974, 1.990 and 2.329 ms to 1.927, 1.885 and 1.993 ms.
The two ordinary RAM copies in `rows-bench` together took 6.881 ms
before and 6.677 ms after. These exclude X11 and display latency.

### Reusing neighboring L2 words

The next change keeps up to 16 recently read words for L1 read ahead.
These are the ranges from two runs per build with the same C33
software, 190 MHz clock, 3 GiB RAM and 2 MiB L2. The direct tests
copy a pixmap into the RGB565 display surface.

| Operation | Overlapping refills | With the read buffer |
| --- | ---: | ---: |
| 1 MiB memcpy | 1.859 ms | 1.558–1.559 ms |
| 1 MiB memcpy+1 | 1.881 ms | 1.773–1.774 ms |
| 1 MiB memmove+1 | 1.983–1.989 ms | 1.967–1.977 ms |
| 1 MiB memset | 0.702 ms | 0.702 ms |
| Direct 1024×768 | 3.301–3.322 ms | 2.857–2.884 ms |
| Direct 940×620, x=40 | 2.576–2.588 ms | 2.258–2.267 ms |
| Direct 940×620, x=41 | 2.927–2.934 ms | 2.816–2.828 ms |

The two 940×620 RAM copies together took 6.78 ms before and 6.39 ms
after, using the median of three `rows-bench` invocations on each
board build. In the 256 MiB Verilator comparison, that pair took
6.80 ms before and 6.31 ms after. The stream, rows, gzip, wc, sort
and MD5 boot took 206,211,374 and 203,971,159 clocks respectively.

### Reading through older stores

The KV260 can now fill the read buffer from both resident lines of
a 128-byte pair. L1 can use a word from it while stores to other
addresses drain, and install a copy source on the clock it uses it.
See the [cache design](../../../kv260/README.md#the-fabric) for the
ordering checks. The new board build also pairs compares and branches.

The first five rows give medians of three runs per build, with
identical software, 3 GiB RAM, 128 KiB L1, 2 MiB L2 and a 190 MHz
clock. Each stream invocation drops the warmup and reports its best
of three samples. Each row-copy invocation reports the median of
seven samples. The direct rows give ranges from two runs on each build
with the same DRM benchmark. They measure the pixmap copy into the
scanout buffer and exclude the time until the panel displays it.

| Operation | Divider build | With pairing and cache changes |
| --- | ---: | ---: |
| 1 MiB memcpy | 1.559 ms | 1.189 ms |
| 1 MiB memcpy+1 | 1.773 ms | 1.176 ms |
| 1 MiB memmove+1 | 1.965 ms | 1.993 ms |
| 1 MiB memset | 0.702 ms | 0.700 ms |
| Both 940×620 RAM copies | 6.334 ms | 5.366 ms |
| Direct 1024×768 | 2.851–2.883 ms | 2.284–2.294 ms |
| Direct 940×620, x=40 | 2.256–2.266 ms | 2.345–2.358 ms |
| Direct 940×620, x=41 | 2.814–2.829 ms | 2.425–2.442 ms |

Alignment matters. Both long forward copies improved, but the
overlapping move and the aligned 940-pixel direct copy got slower.

## Virtio block I/O

Build `disk-bench.c` with the flags above. Run it from a writable ext4
directory on a disposable guest disk with at least 1 MiB free. The test
unlinks its temporary file as soon as it opens it. Each pass writes 1 MiB
and reads it back with `O_DIRECT`, then compares all bytes outside the
timed interval. The first pass warms the caches and allocates extents.
The table gives the best of the next three passes in guest milliseconds.

| Operation | Call size | 32-bit ARM window | 128-bit ARM window |
| --- | ---: | ---: | ---: |
| Read | 4 KiB | 33.651 | 18.642 |
| Write | 4 KiB | 40.417 | 38.930 |
| Read | 64 KiB | 8.172 | 3.863 |
| Write | 64 KiB | 14.117 | 9.960 |

Both runs used the same executable, Linux kernel at `47af81e8`, a 128 KiB
L1 and the 185 MHz KV260 Verilator model. The window width and its AXI
transfer logic changed. The model counts cycles for the guest and the
window transfers. It doesn't charge the guest for time spent executing
the host's virtio code or accessing physical storage. These results
measure the simulated data path and don't predict SD card throughput.

The board results below use the same guest test, a 190 MHz C33, a
128 KiB L1, a 1 MiB L2, 3 GiB of guest RAM and the ARM display output.
Each number is the median of six invocations over two boots. The new
daemon uses a ZynqMP DMA channel to fetch aligned 16–64 KiB buffers
from the fabric window. A guest disk write reads from this window.
The 4 KiB calls and all disk reads still use the CPU loop.

| Operation | Call size | ARM CPU | DMA for large reads from C33 |
| --- | ---: | ---: | ---: |
| Write | 64 KiB | 18.340 ms | 12.575 ms |
| Read | 64 KiB | 6.915 ms | 6.940 ms |
| Write | 4 KiB | 51.871 ms | 53.090 ms |
| Read | 4 KiB | 35.658 ms | 35.522 ms |

The guest uses direct I/O. The ARM kernel can cache the backing file.
All readbacks matched, including a separate run with the new daemon
and the previous driver.

With the 2 MiB L2 bitstream, the same six-invocation comparison gave
9.387 ms for 64 KiB writes and 6.963 ms for 64 KiB reads. The 4 KiB
results were 49.692 ms and 36.251 ms respectively.

### Timer wakeups during flushes

`disk-wake.c` tests whether one C33 thread can wake every 10 ms while
another writes and flushes eight 4 KiB pages. It checks all eight pages
after the writer finishes. Run it in the same writable directory as
`disk-bench`. Use a disposable image for both tests.

Build in wr-linux.

```sh
mkdir -p kv260/build/copy
~/wr-linux/toolchain-mmu/install/bin/c33mmu-linux-musl-gcc -O2 -pthread \
    -o kv260/build/copy/disk-wake linux/musl/bench/disk-wake.c
```

On the host, compare the [three disk modes](../../../kv260/README.md#keeping-the-desktop-responsive-during-disk-io)
with wall-clock timers. The regular emulator uses the actual latency
of the image file. A cached or RAM-backed disk can finish the writes
before the first timer expires.

```sh
make -C emulator wremu-kv260
for mode in inline flush worker; do
    python3 kv260/tools/guest-run.py --disk-mode "$mode" --fast-poweroff \
        --install kv260/build/copy/disk-wake:/wake 'cd /mnt/sd && /wake'
done
```

For a controlled stall, a test build of `wremu-kv260` slept for 100 ms
just before each real `fsync` in `virtio_blk_execute`. These are three
runs per mode with the 3 GiB MMU image. Each row includes the range of
the longest wakeup gap in each run. The delay applies to host flushes.
One guest `fdatasync` can issue several requests.

| Mode | Total time | Timer wakeups | Longest gap |
| --- | ---: | ---: | ---: |
| Inline | 2.02–2.04 s | 25–26 | 216–231 ms |
| Flush | 1.96–1.99 s | 162–163 | 28–30 ms |
| Worker | 1.98–2.02 s | 161–163 | 31–39 ms |

The benefit here is progress during a flush. The times include host
scheduling jitter and don't measure SD card throughput or display latency.
Giving the worker every transfer also adds a handoff per chunk. Cached
4 KiB direct I/O slowed down in the emulator, so the board daemon
defaults to offloading flushes only. Use the full worker when testing
delays on reads and writes too.
