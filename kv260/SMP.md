# Two or four C33 CPUs on the KV260

One Linux kernel schedules native C33 programs across the CPUs in the
FPGA. Each CPU executes its own instruction stream, with its own
registers, branch predictor, MMU, TLB and private caches. CPU0 boots the
kernel and takes device interrupts. The ARM still runs the existing
virtio backends and display service. The ARM CPUs don't appear as Linux
CPUs in the C33 guest.

`LINUX_CORES=1` keeps the original processor and cache configuration.
`LINUX_CORES=2` and `LINUX_CORES=4` select the cluster. One SMP kernel
boots all three configurations. A uniprocessor kernel leaves the extra
CPUs in reset.

## The 155 MHz build

The four-core FPGA image passes timing at 155 MHz. The board still
runs the 190 MHz single-core desktop. **We haven't tested the quad on
the KV260 yet.** These checks ran in Verilator at 155 MHz with 256 MiB
guests, the SMP kernel from this tree and the disk of the release
archive below.

| Test | What passed |
| --- | --- |
| Linux, four CPUs | CPUs 0–3 came online. `smptest 4` passed twice with 2,036 protected increments, 16 remaps, futex and TLS checks. All 81 MMU checks passed. The guest powered off with zero AXI errors. A second boot passed the same tests while the framebuffer was copied through the ARM window under the hold bit. |
| Shell benchmark | Five boots with one, two and four CPUs online each produced the expected byte count, sorted line count, Dillo version and four completed decompressions. |
| Cache and AXI tests | `test-smp`, `test-ram` and `test-window` passed, and so did four million randomized clocks of `test-smp-stress`. The two-core build passed `test-smp` and `test-window`. |

### The 140 MHz release archive

The four-core FPGA image at `2844d66c` passed timing at 140 MHz with
2,048 instruction lines and 1,024 data lines per CPU. The bundle uses
Linux 7.4-rc6 with the SMP changes through `570c7626` and a 128 MiB
desktop disk based on FR8 with updated BusyBox, musl and Pixman.

The local release is `linux/artifacts/kv260-mmu/quad-140.tar.gz`.
Git tracks the source and build instructions. The archive includes
the bitstream, kernel, guest device tree, disk, ARM overlay, test
programs and Vivado reports. The 130 and 120 MHz alternatives in
`other-clocks/` use the same kernel and disk.

#### Completed checks

The log names below are relative to `quad-140/checks/` in the archive.

| Test environment | What passed | Logs |
| --- | --- | --- |
| 140 MHz quad RTL, 3 GiB | Linux brought CPUs 0–3 online. The threads completed 2,036 protected increments, 16 remaps, futex and TLS checks. All 81 MMU checks passed. The guest powered off with zero AXI errors. | `fast140.log` |
| Cache and AXI tests | Four million randomized clocks checked CPU and ARM writes against reference memory. Both framebuffer sizes passed the scattered RAM test across 12,288 blocks. | `checkdefault.build.log` |
| Quad RTL at 120 and 130 MHz | The musl suite passed at 120 MHz. Static and dynamic glibc C and C++ programs passed at 130 MHz. | `msquadrtl.log`, `gl130rtl.log` |
| Functional emulator, four CPUs | Normal X11 startup and shutdown, all nine desktop workloads at 1080p, and three byte-checked network round trips passed. | `stockready4.log`, `xall4.log`, `smpnet4b.log` |

The 140 MHz Linux test used a temporary console-only inittab. The
functional emulator verified the Fluxbox gradient, all four Gears
color and depth hashes, and Dillo's viewport after dragging. Its
60 MHz time base doesn't predict desktop latency on the FPGA. The
longer quad RTL desktop runs stopped before completion. The bitstreams
use the direct-mapped private caches described below.

#### First board run

The bundle assumes the existing [3 GiB RAM driver setup](README.md#giving-the-c33-linux-desktop-3-gib)
and 1080p-capable [desktop service](README.md#start-at-power-on).
Verify the archive before unpacking it. On the development Mac, run
these commands from the repository root.

```sh
cd linux/artifacts/kv260-mmu
shasum -a 256 -c quad-140.tar.gz.sha256
work=$(mktemp -d)
tar -xzf quad-140.tar.gz -C "$work"
cd "$work/quad-140"
shasum -a 256 --quiet -c SHA256SUMS
```

The ARM installation commands in `README.txt` replace the guest disk
and reload the FPGA. Stopping and starting the service alone can reuse
the old fabric. In the C33 guest, check for `0-3` online, four processors
at 140 MHz, and a 60 MHz peripheral timer. Then run the bundled tests.

```sh
cat /sys/devices/system/cpu/online
cat /proc/cpuinfo
/opt/c33/fdpic-smp /opt/c33/smptest 4
/opt/c33/mmutest
cat /proc/interrupts
```

Look for the secondary timer counts under `LOC` and interprocessor
interrupts under `RES` and `CAL`. The remaining desktop comparison is
[Dillo page loading and window dragging at 1080p](PERFORMANCE.md#1080p-desktop-baselines).

## What four CPUs buy us

At 155 MHz, four simultaneous BusyBox decompressions finished **3.13×
as fast** with four CPUs online as with one. Each job decompressed the
same 150,714 bytes to `/dev/null`. These are Verilator measurements.
At each frequency only Linux's `maxcpus` boot option changed. The
kernel, hardware, input and disk stayed fixed. The 140 and 120 MHz rows
use the images and the kernel of the release archive.

| Clock | Online | Four jobs, clocks | Guest time | Speedup | Sequential command mix |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 155 MHz | 1 | 18,131,737 | 116.98 ms | 1.00× | 243.56 ms |
| 155 MHz | 2 | 9,745,177 | 62.87 ms | 1.86× | 221.33 ms |
| 155 MHz | 4 | 5,796,752 | 37.40 ms | 3.13× | 216.38 ms |
| 140 MHz | 1 | 20,118,207 | 143.70 ms | 1.00× | 312.90 ms |
| 140 MHz | 2 | 12,088,656 | 86.35 ms | 1.66× | 289.20 ms |
| 140 MHz | 4 | 7,720,910 | 55.15 ms | 2.61× | 284.23 ms |
| 120 MHz | 1 | 20,178,257 | 168.15 ms | 1.00× | 365.61 ms |
| 120 MHz | 2 | 11,799,108 | 98.33 ms | 1.71× | 337.26 ms |
| 120 MHz | 4 | 8,555,512 | 71.30 ms | 2.36× | 333.76 ms |

With all four CPUs online at 155 MHz, CPUs 0–3 retired 4.92, 5.27, 5.12
and 4.95 million instruction words respectively during the four jobs.
Three boots with four CPUs online took 5,598,604, 5,796,752 and
6,254,621 clocks for the four jobs. The table shows the middle one. The
sequential mix starts a gzip pipeline, a sort pipeline and
`dillo --version` in turn. Processes in one pipeline can overlap, but
the next command waits for it to finish.

The SMP kernel ticks at 250 Hz. An idle CPU takes a waiting task from a
busy CPU on a tick of the busy CPU, so the tick period bounds the time
two jobs share one CPU while another CPU idles. With a 100 Hz tick,
five boots took between 5,623,214 and 7,947,231 clocks for the four
jobs. In the slowest, one CPU retired 8.01 million words and another
1.25 million. The 250 Hz tick adds 0.8% to the sequential mix. A
1000 Hz tick adds 5%.

The separate [165 MHz single-core design](PERFORMANCE.md#combined-four-way-cache-allocator-and-branch-pairing)
took 102.54 ms for the four jobs and 201.28 ms for the sequential mix
with the same userspace. The higher clock still helps one busy thread.
These timings are individual samples. See
[Measuring throughput](#measuring-throughput) to reproduce them.

## Build and run

Use the MMU toolchains and root filesystem from
[the extended core](README.md#the-extended-core). The extra configuration
fragment enables SMP and a 250 Hz tick. The single-core build doesn't
need it.

In the build VM, from the repository root, use a separate output tree.

```sh
out=$PWD/linux/artifacts/kv260-smp
WR_ARTIFACTS="$out" WR_LINUX_BUILD="$HOME/wr-linux/linux-build-smp" \
WR_LINUX_CONFIG_FRAGMENT="$PWD/linux/kv260.config $PWD/linux/kv260-mmu.config $PWD/linux/kv260-smp.config" \
    ./linux/build.sh

export PATH="$HOME/wr-linux/toolchain-mmu/install/bin:$PATH"
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -pthread -o "$out/smptest" kv260/tools/smptest.c
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -pthread -o "$out/mmutest" kv260/tools/mmutest.c
"$HOME/wr-linux/toolchain/install/bin/c33-linux-musl-gcc" -O2 -static -pthread \
    -o "$out/fdpic-smp" kv260/tools/fdpic-smp.c
```

For a debug build, append `$PWD/linux/kv260-smp-debug.config` to
`WR_LINUX_CONFIG_FRAGMENT` in a separate build directory. It enables
spinlock, mutex, per-CPU, high memory and atomic alignment checks.
Inspect `dmesg` after the tests. The C33 compilers report a maximum
scalar alignment of four bytes. Linux's generic 64-bit atomics use
word accesses under a spinlock, so the fragment uses
`CONFIG_DEBUG_ATOMIC_LARGEST_ALIGN`. Checking for eight-byte alignment
instead gives warnings on valid inode version counter accesses.

On the host, set `DISK` to an MMU desktop image. The runner makes a
temporary copy and installs the tests there. Use `--cpus` only with
the functional emulator. It interleaves processors and models timers,
interrupts, reservations and shared memory. It doesn't model contention
in the FPGA memory system.

```sh
out=$PWD/linux/artifacts/kv260-smp
make -C emulator wremu-kv260
printf '%s\n' '::sysinit:/etc/init.d/rcS' 'ttyEP0::respawn:-/bin/sh' > "$out/inittab"
python3 kv260/tools/guest-run.py --kernel "$out/vmlinux" --dtb "$out/kv260.dtb" \
    --disk "$DISK" --ram 256 --cpus 4 --core-time --fast-poweroff \
    --install "$out/inittab:/etc/inittab" \
    --install "$out/smptest:/smptest" --install "$out/mmutest:/mmutest" \
    --install "$out/fdpic-smp:/fdpic-smp" \
    'cat /sys/devices/system/cpu/online' 'cat /proc/cpuinfo' \
    '/fdpic-smp /smptest 4' '/mmutest' 'cat /proc/interrupts'
```

To include the [musl regression programs](README.md#the-elf-system), build
them in the VM with the MMU toolchain. Then use `mmu-test.py` on the
host. With `--cpus`, the runner checks Linux's online CPU list before
running the suite. A kernel that boots only CPU0 fails a four-CPU test.
For a machine with a fixed number of cores, such as Verilator or
`c33-linuxd` on the ARM, use `--expect-cpus 4` in place of `--cpus 4`.
This checks the online list without passing a processor count to the
loader. When testing `maxcpus` in the emulator, use both options to
set different hardware and online counts.

```sh
# In the VM, with out set as above.
C33_LINUX_TARGET=c33mmu-linux-musl C33_TOOLCHAIN_WORK="$HOME/wr-linux/toolchain-mmu" \
WR_MUSL_BUILD="$HOME/wr-linux/musl-build-smp" WR_ARTIFACTS="$out/musl-tests" \
    ./linux/musl/tests.sh

# On the host.
python3 kv260/tools/mmu-test.py --disk "$DISK" --kernel "$out/vmlinux" \
    --dtb "$out/kv260.dtb" --mmutest "$out/mmutest" --musl-tests "$out/musl-tests" \
    --cpus 4 --ram 3072 --core-time --no-compilers --fast-poweroff

# On the ARM with the quad bitstream loaded and the desktop service stopped.
sudo python3 kv260/tools/mmu-test.py --disk "$DISK" --kernel "$out/vmlinux" \
    --dtb "$out/kv260.dtb" --mmutest "$out/mmutest" --musl-tests "$out/musl-tests" \
    --emulator /usr/local/bin/c33-linuxd --expect-cpus 4 --no-compilers
```

Verilator takes the CPU count at build time. `test-smp` runs the cache
and arbitration tests, then boots a bare-metal C33 program. Every CPU
increments the same word 512 times with `ll.w` and `sc.w`. The program
also checks timer wakeup, local and remote interference with reservations,
and concurrent sends to CPU0. Finally all CPUs reserve the completion
length of a virtio RNG request. Each must observe the ARM window's write
to the used ring and fail its subsequent conditional store. Only CPU0
can power off the machine.

For a cache check without a toolchain or guest image, run
`make -C kv260 test-smp-stress`. Verilator runs four seeds for a million
clocks each with the cluster assertions enabled. The test compares each
CPU's instruction fetches and data loads with reference memory while the
CPUs and ARM window change individual byte lanes. It also checks forward
progress under stalls. The normal `test-smp` includes a shorter 20,000
clock run in Icarus.

```sh
make -C kv260 test-smp test-ram test-window LINUX_CORES=4 \
    LINUX_DTB="$out/kv260.dtb" LINUX_KERNEL="$out/vmlinux"

LINUX_TEST_PROFILE="$out/quad.tsv" python3 kv260/tools/guest-run.py \
    --emulator kv260/build/linux-test --mapped --write-through --core-time \
    --kernel "$out/vmlinux" --dtb "$out/kv260.dtb" --disk "$DISK" \
    --ram 3072 --hd --timeout 7200 --fast-poweroff \
    --install "$out/inittab:/etc/inittab" \
    --install "$out/smptest:/smptest" --install "$out/mmutest:/mmutest" \
    'cat /sys/devices/system/cpu/online' 'cat /proc/cpuinfo' \
    'head -16 /proc/meminfo' '/smptest 4' '/mmutest' 'cat /proc/interrupts'
```

The temporary inittab leaves X11 and the network services off for these
tests. For two CPUs, change the count in the build or emulator and pass
`/smptest 2` or `/fdpic-smp /smptest 2`. For a quicker RTL run,
`--ram 256` reduces page initialization at boot.
The test pins one thread to each online CPU. CPU0 mixes kernel
`FUTEX_WAKE_OP` increments with userspace atomic increments to the same
word. The test also checks all five futex operations, including writes
to a private copy of a zero page and faults on read-only and unmapped
pages. It checks byte atomics, mutexes, TLS and migration, then replaces
a mapping at a fixed address 16 times while the other CPUs use it. A
stale translation on a remote CPU fails the test.

## FPGA build

With the project's Vivado VM running, build from the repository root.

```sh
VIVADO_CPUS=4 make -C kv260 fpga-linux LINUX_CORES=4
```

This selects 155 MHz and a temporary 0.20 ns setup margin during
post-route optimization. Vivado writes the bitstream, timing, routing
and utilization reports under `/tmp/kv260-vivado/c33-linux-smp4`.
Use a distinct `FPGA_LINUX_OUT` when experimenting with clocks. A
single-core build still uses `/tmp/kv260-vivado/c33-linux`.

At 155 MHz the quad uses an MMCM feedback multiplier of 15.5 and an
output divider of 10. This keeps the core at exactly 31/20 of the
nominal 100 MHz input. Any quad clock from 80 to 160 MHz that is a
multiple of 1.25 MHz gets an exact ratio the same way. The Linux loader
and the one-shot timers use the nominal clock. The peripheral timer of
CPU0 still runs at 60 MHz.

### Where the LUTs went

Vivado 2026.2 routed all 90,021 nets of the **155 MHz quad** with
zero routing errors. Setup and hold passed across 100,578 endpoints.
The fan output still connects the ARM timer to A12.

| Part of the 155 MHz machine | LUTs | 36 Kb block RAM tiles | UltraRAMs |
| --- | ---: | ---: | ---: |
| Four CPU cores with MMUs | 38,366 | 44 | 0 |
| Private caches, store queue, arbitration and coherence | 10,150 | 32 | 32 |
| L2 | 2,574 | 15.5 | 32 |
| Boot RAM, interrupt and timer registers, AXI and other logic | 3,061 | 8.5 | 0 |
| **Total** | **54,151** | **100** | **64** |
| Available | 117,120 | 144 | 64 |

The whole design uses 22,978 flip-flops and 120 DSPs. The lines of
the private caches use 32 UltraRAMs and the 1 MiB L2 the other 32. The
block RAM of the cluster holds the cache tags. Each core with an MMU
costs 9,325–9,834 LUTs before the private caches. The original
single-core LUT figure included the whole machine. Sharing the memory
controller, L2 and devices leaves 62,969 LUTs and 44 block RAM tiles
free.

The timing reports use nominal constraints after the extra optimization
margin is removed. A build of this cluster without read-ahead and with
2,048 data lines per CPU in block RAM failed setup by 0.226 ns at
160 MHz. The last three rows are the builds of the release archive. To reproduce one from `2844d66c`, set
`LINUX_CLOCK_HZ` and `POST_ROUTE_GUARD_NS` to the first two columns.

| Clock (Hz) | Guard (ns) | Setup slack (ns) | Hold slack (ns) | LUTs | RAM tiles |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 155000000 | 0.20 | +0.154 | +0.002 | 54,151 | 100 |
| 140000000 | 0.20 | +0.139 | +0.005 | 52,663 | 139 |
| 130000000 | 0.20 | +0.200 | +0.003 | 52,478 | 137 |
| 120000000 | 0.12 | +0.269 | +0.013 | 51,870 | 137 |

The two-core build of the current RTL passes at 120 MHz with +0.456 ns
setup slack, +0.011 ns hold slack and 30,953 LUTs.

## Memory and ordering

Each CPU can fetch and load on the same clock independently of the others.
The private caches are direct mapped, physically indexed and physically
tagged, with 16-byte lines. On the quad, `SMP_I_BITS=13` and
`SMP_D_BITS=13` select 8,192 instruction lines and 8,192 data lines
(128 KiB each) per CPU, with the lines in UltraRAM and the tags in block
RAM. A registered bridge connects the cluster and the ARM window
straight to the L2, which is 1 MiB on the quad (`L2_SET_BITS=12`), and
DDR. The bridge passes one request every two clocks, so a window burst
moves one beat in two clocks. The single-core machine keeps the 8 KiB
first-level cache in front of a 2 MiB L2. All CPUs see **one** guest RAM
allocation, up to 3 GiB.

* One CPU store a clock enters a 16-entry store queue. The grant is
  registered. It moves round robin among CPUs with a store and moves
  ahead to a CPU with a store in decode. Admission orders the stores of
  all CPUs and the ARM window, so memory is sequentially consistent and
  `__mb()` in the kernel is a compiler barrier only.
* A queue entry holds one 16-byte line with byte lanes. Stores to the
  same line are merged into the open entry of that line, so a run of
  pushes or a byte loop reaches the L2 as one line store. The queue
  drains when half full, once admissions pause, for an I/O access and
  for the ARM window.
* A read of a RAM line is issued ahead of the queued stores, and the
  bytes of queued stores to that line are laid over the line from the
  L2. One read is outstanding at a time. Misses are taken round robin,
  ahead of the drain until the queue is three quarters full.
* An admitted store is compared with the tags of every private cache in
  the next clock, and matching bytes are updated in the clock after
  that. The ARM window uses the same mechanism. A lookup of a slot in
  either clock is repeated, so FPGA block RAM collision behavior doesn't
  determine the result. A line from the L2 completes the waiting load or
  fetch from a register and is installed in the first clock without a
  check or update. A store to that line in between discards it.
* After an instruction miss, the next line in the same 4 KiB page is
  read ahead while the port is free, and a fetch from a line read ahead
  queues the line after it. Data lines are read ahead the same way
  after misses on two consecutive lines. A line read ahead completes a
  waiting load only when it was read after every store to that line.
* An I/O store is the last entry of the queue until it has left the
  forwarding slot, and an I/O load is issued to an empty queue that
  stays empty until the reply. The queue is therefore empty whenever a
  forwarded access waits for the ARM, and the window stays available
  while the ARM holds the mailbox for a RAM copy.
* A write from another CPU or the ARM window breaks a reservation on the
  same physical line. A CPU's own ordinary stores keep its reservation.
  An exception, `reti` or `sc.w` clears it. See the [ISA](MMU.md#81-llw-and-scw).
* The cluster disables reuse of a saved source line across separate copy
  instructions. A different CPU could have modified it. A single copy
  instruction still uses the wide data path when possible. For example,
  `copy565.w` snapshots two input lines per CPU and packs eight pixels
  into one output line even when the destination overlaps the source.
* The on-chip RAM and boot ROM have a separate instruction port, granted
  round robin. The address is registered, and the word is held in a
  register of the requesting CPU until the fetch is repeated. External
  RAM fetch hits bypass this port.

## Boot and interrupts

The low 16 bits of `%cpuid` hold the zero-based processor number. CPU0
reads the original reset vector at `0x00c00000`. Linux reads the count
from the cluster and releases each secondary in turn after publishing its
stack, idle task and temporary page table. The secondary switches to
kernel mappings, starts a local clock event and joins the scheduler.

The cluster registers start at C33 physical `0x00c00100`. Access each as
a 32-bit word. In the table, `n` is the CPU number.

| Offset | Read | Write |
| --- | --- | --- |
| `0x00` | `0x534d5000` OR CPU count | Ignored |
| `0x10 + 4*n` | Secondary reset vector | Nonzero physical entry releases CPU n. Zero holds it in reset. CPU0 always uses its original vector. |
| `0x20 + 4*n` | Pending software interrupt bits | Set selected bits |
| `0x30 + 4*n` | Zero | Clear selected bits |
| `0x40 + 4*n` | Remaining microseconds | Acknowledge and arm a one-shot timer, or write zero to disarm |

Software interrupts use vector `0xf0` and local timers use `0xf1`, both
at level 7. Linux uses bits 0, 1 and 2 for rescheduling, remote calls
and stopping a CPU. CPU0 retains the 60 MHz peripheral timer. The other
CPUs use the local one-shots. Use whole-MHz fabric clocks for the
microsecond divider. In `/proc/interrupts`, `LOC` counts secondary timer
interrupts, `RES` reschedules and `CAL` remote function calls, including
TLB shootdowns.

Every address-space switch flushes the local TLB. Linux tracks which
CPUs are running each address space, sends synchronous invalidations to
those CPUs on mapping changes and includes every online CPU for shared
kernel mappings. The SMP kernel uses LL/SC for compare-and-exchange,
ticket spinlocks and the 32-bit atomic operations, which are inline
`ll.w`, one ALU instruction and `sc.w`. Masking interrupts on one CPU
can't protect an object shared with another CPU.

Native C33 Linux ELF programs use `%tp` and can run on all CPUs. Legacy
FDPIC programs read a fixed thread-pointer slot shared by an address
space. Linux restricts tasks sharing that slot to one CPU until a native
exec. CPU hotplug and suspend aren't supported in this configuration.
The static `fdpic-smp` test checks inheritance across a thread creation,
an attempt to change CPU affinity and the transition back to native ELF.

## Measuring throughput

[The shell benchmark](PERFORMANCE.md#repeating-the-measurements) accepts
`--parallel`. It runs four copies of BusyBox gzip on the same compressed
text after the original sequential commands. It checks that all four
finish successfully. Elapsed clocks count once per machine clock. The
detailed stall and PC samples describe CPU0. The TSV also records retired
instruction words for each additional CPU. L2 traffic is shared.

To separate the effect of scheduling more CPUs from changes in the
hardware, use the same four-core Verilator executable for every run.
Start with the project DTB and change only the kernel's `maxcpus` limit
in temporary copies. The ordinary DTB brings all four online.

```sh
make -C kv260 linux-test LINUX_CORES=4
git show 6a0e8271:kv260/README.md > "$out/commands.txt"
for n in 1 2 4; do
    dtb="$out/limit-$n.dtb"
    cp "$out/kv260.dtb" "$dtb"
    if [ "$n" -lt 4 ]; then
        args=$(fdtget "$dtb" /chosen bootargs)
        fdtput -t s "$dtb" /chosen bootargs "$args maxcpus=$n"
    fi
    python3 kv260/tools/command-bench.py --parallel --text "$out/commands.txt" \
        --kernel "$out/vmlinux" --dtb "$dtb" --disk "$DISK" \
        --profile "$out/run-$n.tsv" --timeout 7200
    python3 kv260/tools/profile-report.py "$out/run-$n.tsv" \
        --exact --start PARALLEL --end COMPLETE
done
```

To measure libpng decoding and libc copies without process startup, build
the following in the VM using the same Buildroot staging directory as
the desktop image.

```sh
staging=$HOME/wr-linux/kv260/buildroot-build-mmu/staging
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -fno-builtin -pthread \
    -I"$staging/usr/include" -L"$staging/usr/lib" -Wl,-rpath-link,"$staging/usr/lib" \
    kv260/tools/smp-bench.c -lpng -o "$out/smp-bench"
python3 linux/x11/browser-page.py --gallery-png > "$out/gallery.png"
```

Install both files with `guest-run.py` and run `/smp-bench /gallery.png`.
The program divides 32 decodes of the same Dillo gallery image and 256
copies of 4 KiB among one, two or four pinned workers. It times from the
first worker starting to the last finishing, checks the RGB pixels and
compares the copied bytes. These operations measure what can overlap
when work is independent. A single Dillo process doesn't automatically
split its work among four CPUs.
