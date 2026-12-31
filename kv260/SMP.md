# Four C33 CPUs on the KV260

One Linux kernel schedules C33 programs across the four CPUs in the FPGA.
Each CPU has a separate instruction stream, register file, branch predictor,
MMU, TLB and pair of private caches. CPU0 boots the kernel and takes device
interrupts. The ARM runs the virtio backends and the display service.

## Scaling

At 160 MHz, four simultaneous BusyBox decompressions finished **3.32×
as fast** with four CPUs online as with one. Each job decompressed the
same 150,714 bytes to `/dev/null`. These are Verilator measurements.
Only the `maxcpus` boot option changed between the rows. The kernel,
hardware, input and disk stayed fixed.

| Clock | Online | Four jobs, clocks | Guest time | Speedup | Sequential command mix |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 160 MHz | 1 | 17,512,342 | 109.45 ms | 1.00× | 228.92 ms |
| 160 MHz | 2 | 9,308,390 | 58.18 ms | 1.88× | 203.12 ms |
| 160 MHz | 4 | 5,272,381 | 32.95 ms | 3.32× | 201.32 ms |

With all four CPUs online at 160 MHz, CPUs 0–3 retired 5.04, 5.11, 5.10
and 4.80 million instruction words respectively during the four jobs.
The time for the four jobs moves by several percent between boots with
the placement of the jobs on the CPUs. The
sequential mix starts a gzip pipeline, a sort pipeline and
`dillo --version` in turn. Processes in one pipeline can overlap, but
the next command waits for it to finish.

One multi-core scheduler domain covers the four CPUs, which share the
L2 (`ARCH_SUPPORTS_SCHED_MC` and `cpu_coregroup_mask()` in
`asm/topology.h`), so a task that wakes is placed on an idle CPU. Four
jobs of four gunzips each took 19.59 million clocks with four CPUs
online and 66.51 million with one CPU online, 3.40 times as fast, with
3.73 CPUs awake on average (`scale160-*.log`).

The SMP kernel ticks at 250 Hz. An idle CPU takes a waiting task from a
busy CPU on a tick of the busy CPU, so the tick period bounds the time
two jobs share one CPU while another CPU idles. With a 100 Hz tick,
five boots took between 5,623,214 and 7,947,231 clocks for the four
jobs. In the slowest, one CPU retired 8.01 million words and another
1.25 million. The 250 Hz tick adds 0.8% to the sequential mix. A
1000 Hz tick adds 5%.

See [Measuring throughput](#measuring-throughput) to reproduce these
measurements.

## Build and run

[The README](README.md#build-and-test) builds the kernel and `mmutest`. The
test programs of the four CPUs are built in the VM.

```sh
out=$PWD/linux/artifacts/kv260-mmu
export PATH="$HOME/wr-linux/toolchain-mmu/install/bin:$PATH"
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -static -pthread -o "$out/smptest" kv260/tools/smptest.c -latomic
"$HOME/wr-linux/toolchain/install/bin/c33-linux-musl-gcc" -O2 -static -pthread \
    -o "$out/fdpic-smp" kv260/tools/fdpic-smp.c
```

On the host, set `DISK` to an MMU desktop image. The runner makes a
temporary copy and installs the tests there. The functional emulator
interleaves the processors and models timers, interrupts, reservations and
shared memory. It doesn't model contention in the FPGA memory system.

```sh
out=$PWD/linux/artifacts/kv260-mmu
make -C emulator wremu-kv260
printf '%s\n' '::sysinit:/etc/init.d/rcS' 'ttyEP0::respawn:-/bin/sh' > "$out/inittab"
python3 kv260/tools/guest-run.py --kernel "$out/vmlinux" --dtb "$out/kv260.dtb" \
    --disk "$DISK" --ram 256 --core-time --fast-poweroff \
    --install "$out/inittab:/etc/inittab" \
    --install "$out/smptest:/smptest" --install "$out/mmutest:/mmutest" \
    --install "$out/fdpic-smp:/fdpic-smp" \
    'cat /sys/devices/system/cpu/online' 'cat /proc/cpuinfo' \
    '/fdpic-smp /smptest 4' '/mmutest' 'cat /proc/interrupts'
```

To include the [musl regression programs](README.md#the-elf-system), build
them in the VM with the MMU toolchain. Then use `mmu-test.py` on the
host. The runner checks that Linux has four CPUs online before it runs the
suite.

```sh
# In the VM, with out set as above.
C33_LINUX_TARGET=c33mmu-linux-musl C33_TOOLCHAIN_WORK="$HOME/wr-linux/toolchain-mmu" \
WR_MUSL_BUILD="$HOME/wr-linux/musl-build-mmu" WR_ARTIFACTS="$out/musl-tests" \
    ./linux/musl/tests.sh

# On the host.
python3 kv260/tools/mmu-test.py --disk "$DISK" --kernel "$out/vmlinux" \
    --dtb "$out/kv260.dtb" --mmutest "$out/mmutest" --musl-tests "$out/musl-tests" \
    --ram 3072 --core-time --no-compilers --fast-poweroff

# On the ARM with the bitstream loaded and the desktop service stopped.
sudo python3 kv260/tools/mmu-test.py --disk "$DISK" --kernel "$out/vmlinux" \
    --dtb "$out/kv260.dtb" --mmutest "$out/mmutest" --musl-tests "$out/musl-tests" \
    --emulator /usr/local/bin/c33-linuxd --no-compilers
```

`test-smp` runs the cache and arbitration tests, then boots a bare-metal
C33 program. The CPUs store distinct vectors at all 16 byte offsets and
check the results with vector and scalar loads. Every CPU then increments
the same word 512 times with `ll.w` and `sc.w`, then a pair
of words with `ll.d` and `sc.d`, where both words must always be equal.
The program also checks timer wakeup, local and remote interference with reservations,
and concurrent sends to CPU0. Finally all CPUs reserve the completion
length of a virtio RNG request. Each must observe the write of the ARM
window to the used ring, and the next conditional store must fail. Only CPU0
can power off the machine.

For a cache check without a toolchain or guest image, run
`make -C kv260 test-smp-stress`. Verilator runs four seeds for a million
clocks each with the cluster assertions enabled. The test compares each
CPU's instruction fetches and data loads with reference memory while the
CPUs and ARM window change individual byte lanes. It also checks forward
progress under stalls. The normal `test-smp` includes a shorter 20,000
clock run in Icarus.

```sh
make -C kv260 test-smp test-ram test-window \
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
tests. For a quicker RTL run,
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
VIVADO_CPUS=4 make -C kv260 fpga-linux
```

Vivado writes the bitstream and the timing, routing and utilization
reports under `/tmp/kv260-vivado/c33-linux` (`FPGA_OUT`). A temporary
0.20 ns setup margin applies during post-route optimization
(`POST_ROUTE_GUARD_NS`).

At 160 MHz the MMCM has a feedback multiplier of 16 and an output divider
of 10. This keeps the cores at exactly 8/5 of the nominal 100 MHz input.
Any clock from 80 to 160 MHz that is a multiple of 1.25 MHz (`CLOCK_HZ`)
gets an exact ratio the same way. The Linux loader and the one-shot timers
use the nominal clock. The peripheral timer of CPU0 runs at 60 MHz.

### Four CPUs with SIMD at 160 MHz

Vivado 2026.2 reported these CLB LUT counts on the K26 with
`Performance_Explore`. Setup and hold are the worst slacks after routing
the fan and restoring nominal clock uncertainty. The original SIMD build
stopped before routing finished, so only its synthesis and placement
counts are available.

| Build | Synthesized | Placed | Routed | Setup (ns) | Hold (ns) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Original SIMD (`c33-linux-smp4`) | 104,240 | 103,626 | — | — | — |
| Shared shifter and revised vector dispatch (`9c621038`) | 102,478 | 101,883 | 101,976 | +0.048 | +0.003 |
| Shared alignment and rounding logic (`3cfca464`) | 100,997 | 100,130 | 100,200 | −0.042 | +0.004 |
| Earlier RAM checks and shared conversions (`7831c281`) | 99,416 | 98,495 | 98,496 | +0.084 | +0.005 |

At `7831c281` the routed design uses 84.10% of the 117,120 LUTs,
38,145 registers, 280 DSPs, 100 of 144 block RAM tiles and all 64
UltraRAMs. The worst setup path runs from the cluster select register
to the ARM window state machine. The worst setup path ending in a vector
unit has +0.138 ns slack. Check both `timing.rpt` and `vector-timing.rpt`
after changes. The intermediate build at `3cfca464` missed setup despite
positive slack before routing.

## Memory and ordering

Each CPU can fetch and load on the same clock independently of the others.
The private caches are direct mapped, physically indexed and physically
tagged, with 16-byte lines: 8,192 instruction lines and 8,192 data lines
(128 KiB each) per CPU, with the lines in UltraRAM and the tags in block
RAM. A bridge with a 16-entry request queue connects the cluster and the
ARM window to the 1 MiB L2 and DDR. The L2 takes one request a clock while
lookups hit. A store is complete for the port once it is in the queue,
and a read of the cluster for an empty queue reaches the L2 in the clock
of the request, so the line of a hit is back in the next clock. A window
burst stores one beat a clock and reads one beat in two clocks. All CPUs see **one** guest RAM
allocation, up to 3 GiB.

* One CPU store a clock enters a 16-entry store queue. The grant is
  registered. It moves round robin among CPUs with a store and moves
  ahead to a CPU with a store in decode, unless the CPU with the grant
  has a store held or another store in decode. Admission orders the stores of
  all CPUs and the ARM window, so memory is sequentially consistent and
  `__mb()` in the kernel is a compiler barrier only.
* A queue entry holds one 16-byte line with byte lanes. Stores to the
  same line are merged into the open entry of that line, so a run of
  pushes or a byte loop reaches the L2 as one line store. The queue
  drains when half full, once admissions pause, for an I/O access and
  for the ARM window.
* A read of a RAM line is issued ahead of the queued stores, and the
  bytes of queued stores to that line are laid over the line from the
  L2. One read is outstanding at a time, and queued stores are issued
  behind it. Misses are taken round robin, ahead of the drain until the
  queue is three quarters full.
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
* A window beat waits until the store queue is empty. Between the beats
  of a burst, up to four held CPU stores are admitted before the queue
  drains for the next beat.
* A write from another CPU or the ARM window breaks a reservation on the
  same physical line. Ordinary stores of the CPU that holds the reservation keep it.
  An exception, `reti`, `sc.w` or `sc.d` clears it. See the
  [ISA](MMU.md#81-llw-and-scw).
* `sc.d` enters the store queue as one store of eight bytes. `ll.d` reads
  the two words in turn under one reservation. A store to the line from
  another CPU between the two reads clears the reservation, and both words
  are read again.
* A copy instruction reads the source lines again each time, because a
  different CPU could have modified them. `copyu.w` snapshots two input
  lines and writes one output line even when the destination overlaps the
  source.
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
hardware, start with the project DTB and change only the `maxcpus` limit of the kernel
in temporary copies. The ordinary DTB brings all four online.

```sh
make -C kv260 linux-test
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

The four jobs of the shell benchmark last about 33 ms, so starting them
and the placement of each on a CPU are a visible share of the time.
`smp-scale.py` runs four jobs of four decompressions each and prints
the clocks, the words of each CPU, the average number of CPUs awake,
and the words and memory stalls per awake clock. Fewer CPUs awake than
jobs is time lost by Linux. Fewer words per awake clock than with
`maxcpus=1` is contention in the memory system. `profile-diff.py`
prints every counter of the profile over the same interval for several
runs side by side.

```sh
for n in 1 4; do
    python3 kv260/tools/smp-scale.py --text "$out/commands.txt" \
        --kernel "$out/vmlinux" --dtb "$out/limit-$n.dtb" --disk "$DISK" \
        --profile "$out/scale-$n.tsv" --timeout 2400
done
python3 kv260/tools/profile-diff.py PARALLEL COMPLETE "$out/scale-1.tsv" "$out/scale-4.tsv"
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
