# Making the KV260 C33 faster

The [desktop overview](OVERVIEW.md) describes the 190 MHz machine that
ran on the board. The timing experiments below run Linux in Verilator.
Vivado checks the clock and resource costs independently. The board
wasn't available for these tests. The [quad results](#four-c33-cpus)
separate the effect of bringing more CPUs online from changes to the
hardware and software.

## What the extra LUTs do

* The processor can issue two 16-bit words together. A second integer
  lane can work alongside a load, store or ALU operation. It has its own
  register reads, arithmetic, result port and forwarding. Dependencies,
  faults and delay slots restrict which words can pair.
* Decode also combines common dependent operations. It can scale an
  array index and add its base, combine a compare with a conditional
  jump, or start a compare while its load is still in flight. A predicted
  return lets the following instruction start while the CPU checks the
  return address in memory.
* A 2,048-entry target table can start a fetch before decode has
  calculated the destination. Decode checks the full address. A stale
  entry costs a retry, and a fault on the discarded path can't reach the
  guest. Two banks of direction counters track the two halfwords in a
  fetch independently.
* The single core can reuse a source line between unaligned 16-byte
  copy instructions. The [quad](SMP.md#memory-and-ordering) rereads it
  because another CPU could have written it. Backward moves can subtract
  the next offset in the second lane. The L2 can overlap a full store
  with the following tag lookup.

## First routed dual-issue build

The first comparison uses the desktop RTL at `6a0e8271` and the
dual-issue design at `de6ef0d0`. The latter uses Vivado's
`Performance_Explore` strategy at 175 MHz with a 0.5 ns setup guard
during post-route optimization. Timing below is measured at the target
period after removing that temporary guard.

| Routed design | Desktop | Dual issue | Device capacity |
| --- | ---: | ---: | ---: |
| Clock | 190 MHz | 175 MHz | |
| Setup slack | +0.056 ns | +0.139 ns | |
| Hold slack | +0.002 ns | +0.004 ns | |
| LUTs | 15,228 | 19,101 | 117,120 |
| Registers | 6,842 | 7,728 | 234,240 |
| Block RAM tiles | 72.5 | 104.5 | 144 |
| UltraRAM blocks | 64 | 64 | 64 |
| DSP slices | 30 | 30 | 1,248 |

The 175 MHz build routed all 39,570 nets. The CPU accounts for 10,189
LUTs, including 1,712 in the register file. L1 uses 2,297, L2 uses 3,371
and the MMU uses 1,186. Most LUTs remain free. The paths between the
register file, branch logic and RAMs still have to settle within one
clock, and all the UltraRAM is already in L2.

## Measurements at each design's clock

Both models booted the same Linux kernel, DTB and desktop disk with
256 MiB of scattered RAM and framebuffer write-through. The DDR model
converts a 240 ns read latency to clocks at each frequency. The
simulated X server used 1024×768. The physical desktop runs at 1080p.

| Simulated workload | Desktop at 190 MHz | Dual issue at 175 MHz |
| --- | ---: | ---: |
| Shell commands, `BEGIN` through `END` | 60,760,091 clocks | 49,691,700 clocks |
| Same commands, elapsed guest time | 319.79 ms | 283.95 ms |
| 1 MiB `memcpy` | 1,225 µs | 961 µs |
| 1 MiB `memcpy`, shifted one byte | 1,175 µs | 977 µs |
| 1 MiB overlapping `memmove`, one byte apart | 2,044 µs | 1,098 µs |
| 1 MiB `memset` | 705 µs | 482 µs |
| 940×620 row copies, both passes | 5.38 ms | 5.09 ms |
| GLX gears, 400×400, 12 frames | 37.32 FPS | 40.31 FPS |

The slower clock still completed the shell commands in 11.2% less
time. Paired words rose from 6.80 to 13.98 million. Empty fetch cycles
fell from 5.03 to 3.20 million and load-use stalls from 3.07 to 2.00
million. All four GLX reference poses matched in both color and depth.

## Later changes measured at a common clock

After the first route, `115b118a` gave the instruction and data caches
independent 128 KiB RAMs in place of the two copies of a unified
cache. `35627a85` lets an ordinary instruction issue with a following
`EXT` prefix. `adbc4c86` pipelines the ARM's guest RAM window.
At a fixed simulated 190 MHz the command mix through `adbc4c86` took
47.72 million clocks, including 14.72 million paired words. The fixed
clock isolates the cycle count. It doesn't certify FPGA timing.

The following direct I/O test changes just the window, starting from
the RTL in `e8680c4f`. Each pass writes 1 MiB to a disposable ext4 disk,
reads it back and checks the bytes. The table gives the best of three
passes after warming up. The simulator models AXI transfers but doesn't
charge the guest for host disk latency or daemon CPU time.

| Operation | Call size | Before | Pipelined |
| --- | ---: | ---: | ---: |
| Write | 4 KiB | 24.48 ms | 17.03 ms |
| Read | 4 KiB | 13.58 ms | 13.24 ms |
| Write | 64 KiB | 4.33 ms | 3.22 ms |
| Read | 64 KiB | 2.85 ms | 2.51 ms |

## Splitting the caches at 175 MHz

A second route paired the RTL at `e8680c4f` with the delay-slot
predecode and split comparisons from `58972dd7`. It used the same
175 MHz implementation settings as the first route. The independent
caches reuse the two existing data arrays. This version used 19,109
LUTs, 7,648 registers and 104.5 block RAM tiles with +0.090 ns setup
and +0.002 ns hold slack.

At that clock, the simulated commands took 48,043,066 cycles
(274.53 ms), down another 3.3% from the first route. A 1 MiB copy
took 957 µs aligned or 971 µs shifted by one byte. The overlapping
move took 1,074 µs and the fill took 481 µs. These runs predate
the pipelined ARM window and the hybrid branch predictor.

## Using block RAM for prediction

The branch history and early target tables now fit in block RAM.
A stale target redirects fetch through the normal branch resolution
path. Load-dependent comparisons can start before all of the operands
arrive. The later address changes separate low-bit alignment checks
from the full address addition and shorten translation selection.

The figures below are from successful Vivado routes of the complete
Linux design. Each used 112.5 block RAM tiles, 64 UltraRAMs and 30 DSPs.
The clock column gives the tested setting. Faster clocks would need
their own timing checks.

| RTL through | Clock | LUTs | Flip-flops | Setup slack | Hold slack |
| --- | ---: | ---: | ---: | ---: | ---: |
| Prediction and comparison, `5fc762e6` | 175 MHz | 18,100 | 8,003 | +0.041 ns | +0.001 ns |
| Address and translation, `3a7dc5cc` | 175 MHz | 18,003 | 8,017 | +0.185 ns | +0.001 ns |
| L2 streaming, `3664b457` | 170 MHz | 18,196 | 8,020 | +0.173 ns | +0.010 ns |

### Software and core together

With the original guest on the first of these routes, the command
mix took 47,219,563 clocks (269.83 ms). Updating the guest brought it
to 37,319,493 clocks (213.25 ms) on the same core. The kernel limits
speculative file reads on page faults and streams copies and clears.
The musl loader reuses symbol hashes. BusyBox uses the optional CRC
instruction during decompression and batches more work in inflate,
`wc` and `sort`.

A fresh BusyBox build using GCC through `f9e430e3` took 36,911,387
clocks (210.92 ms). That puts the whole stack 34% below the original
190 MHz machine's simulated 319.79 ms. A matching rebuild without the
GCC change took 36,976,408 clocks, so the incremental compiler effect
on this mix is small. On the 170 MHz L2 route, the same updated guest
took 36,602,620 clocks (215.31 ms). Its cycle savings didn't cover
the lower clock on this workload.

### Streaming through L2

Read-ahead now continues through L2 hits. If a streaming read miss
would evict a dirty line, the burst can supply the requester and
the stream buffer while keeping the dirty line in the cache.
These measurements isolate the L2 changes at 175 MHz in simulation.
The last column repeats the workloads on the 170 MHz configuration
that passed routing. Row times are medians of seven samples.

| Workload | Prior L2, 175 MHz | Streaming L2, 175 MHz | Streaming build, 170 MHz |
| --- | ---: | ---: | ---: |
| 1 MiB aligned copy | 920 µs | 881 µs | 915 µs |
| 1 MiB copy, source shifted by one byte | 974 µs | 905 µs | 930 µs |
| 1 MiB overlapping move by one byte | 1,075 µs | 962 µs | 991 µs |
| 1 MiB fill | 401 µs | 401 µs | 413 µs |
| 940×620 rows, both passes | 4.830 ms | 4.132 ms | 4.198 ms |

The row benchmark measures both copies needed for a window update.
It doesn't include input handling, painting the application or waiting
for scanout. Those costs need a separate desktop run.

## Branches, translation and the command mix

The core through `dadf682d` pairs more ordered comparisons and masks
with branches, including taken branches that cross a fetch boundary.
The hybrid predictor uses three-bit counters. Data translation hints
spread power-of-two page strides over more slots. For example, comparing
two 64 KiB ranges spaced 16 MiB apart in `tlb-bench` fell from 1,669 µs
to 357–358 µs at a common 175 MHz in Verilator.

Vivado routed this core at **170 MHz** with 18,593 LUTs, 8,165 registers,
115.5 block RAM tiles and 64 UltraRAMs. Final slack was +0.069 ns setup
and +0.005 ns hold. This version still uses the direct-mapped instruction
cache. With the kernel through `1f834e04`, musl through `7ea53a1b` and
BusyBox through `23e1ab38`, the same command mix took 34,352,569 clocks
in the 170 MHz model. That's 202.07 ms, down 36.8% from 319.79 ms on
the original 190 MHz model. This comparison includes software changes.

In an isolated 175 MHz comparison, caching bit masks in the unused
space in each Huffman entry brought BusyBox gunzip from 22.26 and
22.07 ms in the surrounding control runs to 21.09 ms. The table entries
remain eight bytes and BusyBox text grew by 40 bytes. The
[loader results](../linux/musl/bench/README.md) measure process startup
separately.

### Four-way instruction cache

These two 175 MHz simulations use identical guest software, including
BusyBox through `2ceaa767`, and the same core at `c3302d40`. The second
run adds the cache changes from `5ba1619f`. Both instruction caches hold
128 KiB. The four-way version checks all tags but predicts the data
bank, so a bad guess can cost a retry even on a hit.

| Command mix, BEGIN through END | Direct-mapped | Four-way |
| --- | ---: | ---: |
| Clocks | 34,739,801 | 34,002,606 |
| Empty fetch queue clocks | 2,598,531 | 2,027,028 |
| L2 reads | 403,492 | 312,386 |
| L2 misses | 50,377 | 49,898 |

The four-way cache saved about 2.1% of the clocks and 22.6% of the L2
reads in this pair. Most of the avoided reads would have hit in L2.
The 175 MHz setting here specifies the simulator clock.

In a separate 175 MHz desktop comparison, Dillo displayed a local
32-comment discussion at 1920×1080. First content appeared in 1.215 s
with the four-way cache, down from 1.228 s. The full paint took 1.341 s,
down from 1.367 s. Both runs produced pixel hash `d9a8f2c0`. The newer
build also includes the instruction TLB hint change in `8958b0b6`.

Vivado routed `5ba1619f` at 170 MHz with 19,526 LUTs, 8,552 registers,
131.5 block RAM tiles and 64 UltraRAMs. The final setup and hold
slacks were +0.032 ns and +0.010 ns. The four-way design uses 16
more block RAM tiles than the previous 170 MHz build.

### Pairing a memory access with a branch

An ordinary load or store leaves the flags alone. In `2965b077` the
core can check a non-delayed conditional branch at the same time.
The comparison below uses the four-way cache, the kernel and core
through `74585330`, BusyBox through `23e1ab38` and musl through patch
0036 on both sides. Only the pairing logic changes. Each model ran
at 175 MHz with 256 MiB of guest RAM in Verilator.

| Guest clocks | Before | With pairing |
| --- | ---: | ---: |
| Command mix, `BEGIN` through `END` | 33,567,696 | 33,319,477 |
| Four repetitions in a shell script | 96,697,196 | 96,351,530 |
| Of those, `gzip -dc /text.gz \| wc -c` | 20,384,762 | 20,021,148 |
| `gzip -dc /text.gz \| sort \| wc -l` | 35,546,081 | 35,700,209 |
| `dillo --version` | 40,766,353 | 40,630,173 |

The single run saved 0.74% of the clocks. The script printed a marker
before each command and after each repetition, so it spent less time
in the serial console. All four repetitions improved, by 0.36% in
total. Pairing saved 1.78% in the first pipeline and cost 0.43% in
the pipeline with `sort`. The core issued 1,296,257 more pairs but also
spent 318,793 more clocks with an empty fetch queue.

### Combined four-way cache, allocator and branch pairing

The build through `8540879a` met timing at **165 MHz**. Vivado routed
all 41,499 nets with +0.088 ns setup slack and +0.011 ns hold slack.
It used 19,742 LUTs, 8,539 registers, 131.5 block RAM tiles, 64 UltraRAMs
and 30 DSPs. At 170 MHz the same RTL missed setup by 0.119 ns.

| Linux command mix in Verilator | Clocks | Guest time |
| --- | ---: | ---: |
| Previous direct-mapped build at 170 MHz | 34,352,569 | 202.07 ms |
| Combined build at 165 MHz | 33,252,029 | 201.53 ms |
| Combined model at 170 MHz, missed FPGA timing | 33,252,279 | 195.60 ms |

The combined build needed 3.2% fewer clocks, but the lower frequency
left the elapsed times within 0.3% of each other. That's too close
to claim a noticeable improvement in this workload. The
[allocation tests](../linux/musl/bench/README.md#allocator) show where
the software savings are larger.

Both simulated clocks passed all 81 Linux MMU checks with the 60 MHz
timer. The 170 MHz simulation also passed the 1080p desktop test with
the same Dillo pixel hash, `d9a8f2c0`. These are offline results.
The board hasn't run this build.

## Copying 32-bit windows to the RGB565 desktop

The `copy565.w` extension in `7dfbd5e0` repurposes the two source lines
already saved by the L1 for unaligned copies. The store selects the
red, green and blue bits of eight pixels. The kernel advertises the
instruction through `AT_HWCAP`. Pixman patch 0015 tests that bit before
using the instruction, so the same library still runs on older cores.

In Verilator at 175 MHz, `pix-bench --windows` on this revision took
2,748 µs to present an aligned 400×400 rectangle with the previous
Pixman library and 743 µs with patch 0015. Those are averages over six
copies after warmup. Both libraries passed the clipped and masked
pixel checks, including reversed rows and RGB and BGR layouts.

A separate 175 MHz simulation included the candidate scalar read-ahead
and ordered branch changes. Switching only the Pixman library cut
the same rectangle from 2,458 µs to 749 µs. With a 1920×1080 desktop,
`desktop-bench.py --hd --only gears --frames 12` went from 42.05 to
45.04 FPS for the 400×400 GLX window. The RGBA and depth hashes for
all four poses matched. This test includes drawing the gears, so its
speedup is smaller than the conversion speedup. These measurements
don't establish the maximum clock or actual display latency.

## Four C33 CPUs

The [SMP machine](SMP.md) runs one Linux kernel across four cores.
These Verilator runs used the same BusyBox, libc, Dillo and compressed
input on 256 MiB guests. The first row uses the uniprocessor kernel.
The next four rows use the SMP kernel at `570c7626`, and the 120 to
140 MHz rows the quad at `2844d66c` with 2,048 instruction lines and
1,024 data lines per CPU. The 155 MHz row uses the quad at `49bd371f`
and the SMP kernel at `377f8f26`, with inline atomic operations and a
250 Hz tick. The last row uses the current quad and SMP kernel from the
[release archive](SMP.md#the-160-mhz-build). The two workloads use
different amounts of work, so compare times down each column.

| Machine | Four concurrent gunzips | Sequential shell mix | `dillo --version` in the mix |
| --- | ---: | ---: | ---: |
| One core at 165 MHz, UP kernel | 102.54 ms | 201.28 ms | 96.33 ms |
| One core at 165 MHz, SMP kernel | 107.03 ms | 221.03 ms | 107.44 ms |
| Four cores at 120 MHz | 71.30 ms | 333.76 ms | 184.94 ms |
| Four cores at 130 MHz | 59.79 ms | 306.76 ms | 169.89 ms |
| Four cores at 140 MHz | 55.15 ms | 284.23 ms | 157.92 ms |
| Four cores at 155 MHz | 37.40 ms | 216.38 ms | 122.21 ms |
| Four cores at 160 MHz | 32.95 ms | 201.32 ms | 111.92 ms |

At 160 MHz the four decompressions finished in 5,272,381 clocks. CPUs
0–3 retired 5.04, 5.11, 5.10 and 4.80 million instruction words during
that interval. The 165 MHz single core with its UP kernel took 16,919,232
clocks, giving the quad **3.11× the throughput**. The sequential mix
took 32,210,781 clocks on the quad and 33,211,814 on the single core,
the same time to within 0.1%. The Dillo command
measures startup and library loading. It doesn't paint a page.

The 160 MHz quad differs from the 155 MHz one in three ways. The L2
takes one request a clock while lookups hit, a read of the cluster
reaches it in the clock of the request, and CPU stores are admitted
between the beats of an ARM window burst. The kernel has a multi-core
scheduler domain over the four CPUs, so a task that wakes is placed on
an idle CPU. The kernel also uses the full slab allocator with per-CPU
caches in place of `SLUB_TINY`.

The 155 MHz quad differs from the 140 MHz one in the memory system as
well as the clock. Each CPU has 8,192 instruction lines and 8,192 data
lines in place of 2,048 and 1,024. Stores from all CPUs pass through
one gathering queue, reads are issued ahead of queued stores, and the
cluster is connected to the L2 without the shared cache in between.
[Memory and ordering](SMP.md#memory-and-ordering) describes the design.
At a fixed 140 MHz in simulation, the sequential mix takes 1.7% fewer
clocks with the next instruction line read ahead. At 155 MHz it takes
2.2% fewer clocks with 8,192 data lines per CPU than with 2,048.

To measure scaling alone, [limit the number of CPUs Linux brings
online](SMP.md#measuring-throughput) while leaving the hardware and
kernel unchanged. The four-job speedup from one to four online CPUs
was 2.36× at 120 MHz, 2.61× at 140 MHz, 3.13× at 155 MHz and 3.32× at
160 MHz.

### Comparison with the 190 MHz desktop

The first row uses the [deployed desktop's](OVERVIEW.md) 190 MHz RTL,
rebuilt from `6a0e8271`, the 1080p kernel and the clean FR8 disk. These
times come from Verilator. All five boots used the same command script,
input and guest memory size as above. Each step changes one part of
the system.

| Machine | Kernel | BusyBox and libc | Four gunzips | Sequential mix | `dillo --version` |
| --- | --- | --- | ---: | ---: | ---: |
| Single at 190 MHz | UP | FR8 | 218.59 ms | 321.23 ms | 133.87 ms |
| Single at 190 MHz | SMP | FR8 | 219.09 ms | 332.14 ms | 137.79 ms |
| Quad at 130 MHz | SMP | FR8 | 87.41 ms | 382.31 ms | 186.59 ms |
| Quad at 140 MHz | SMP | FR8 | 86.70 ms | 355.96 ms | 173.73 ms |
| Quad at 140 MHz | SMP | Updated | 55.15 ms | 284.23 ms | 157.92 ms |

With the kernel and disk held fixed, the 140 MHz quad ran the parallel
jobs **2.53× as fast** as the 190 MHz design. The two runs retired 36.69
and 36.68 million instruction words respectively. The sequential mix
took 7% longer on the quad. Updating BusyBox and libc on the quad
improved four-job throughput another 1.57×. The full 3.96× gain
includes the software changes and earlier improvements to the core.

### Image decoding and memory copies on four CPUs

[smp-bench](SMP.md#measuring-throughput) splits a fixed batch of work
among threads pinned to separate CPUs. The table gives the median of
five samples per row from one 3 GiB Linux boot per machine in Verilator
with the framebuffer set to 1080p. All four CPUs stayed online on the
quad, even in the one-worker runs. Each batch starts with the first
worker and ends when the last one finishes.

| Machine | Workers | Decode 32 PNGs | Copy 1 MiB in 4 KiB blocks |
| --- | ---: | ---: | ---: |
| Single at 165 MHz | 1 | 107.39 ms | 1.055 ms |
| Quad at 120 MHz | 1 | 168.34 ms | 1.585 ms |
| Quad at 120 MHz | 2 | 108.76 ms | 1.280 ms |
| Quad at 120 MHz | 4 | 89.17 ms | 1.567 ms |
| Quad at 130 MHz | 1 | 161.49 ms | 1.442 ms |
| Quad at 130 MHz | 2 | 104.94 ms | 1.372 ms |
| Quad at 130 MHz | 4 | 85.78 ms | 1.307 ms |
| Quad at 140 MHz | 1 | 147.69 ms | 1.383 ms |
| Quad at 140 MHz | 2 | 94.99 ms | 1.089 ms |
| Quad at 140 MHz | 4 | 78.49 ms | 1.166 ms |

At 140 MHz, four workers decoded the Dillo gallery image **1.88× as
fast** as one worker on the same machine and **1.37× as fast** as
the 165 MHz single core. This measures independent calls to libpng.
It doesn't measure how quickly Dillo paints a page.

Each worker repeatedly copies its own hot 4 KiB buffer. Reads can hit
independently, but all writes use one shared store port. Adding CPUs
helped much less here. The two-worker times at 140 MHz ranged from
1.040 to 1.291 ms, overlapping the four-worker range of 1.127–1.358 ms.
The single-core design had the fastest median for this copy.
Use the streaming copy tests above for large, distinct buffers.

### 1080p desktop baselines

The [four-core functional emulator](SMP.md#completed-checks) passed
the desktop suite. The quad Verilator runs stopped before completing
the drags, so we don't yet have a quad latency comparison. These two
**single-core** Verilator runs finished at 1920×1080 with 3 GiB of RAM
and direct scanout. The 190 MHz run used the original FR8 desktop and
RTL from `6a0e8271`. Its Verilator harness included the 1080p support
from `8eeee518` and the real-time clock from `bc99e9ab`. The 165 MHz
run used the newer core and updated desktop software.

| Measurement | 190 MHz FR8 | 165 MHz updated |
| --- | ---: | ---: |
| Dillo first visible content | 1,456.76 ms | 1,323.16 ms |
| Dillo last visible update during load | 1,609.81 ms | 1,464.88 ms |
| Longest gap during a 768×508 window drag at 125 Hz | 16.08 ms | 14.86 ms |
| Longest gap during a 940×648 Dillo drag at 60 Hz | 18.98 ms | 20.10 ms |
| Longest gap during a 940×648 Dillo drag at 125 Hz | 18.35 ms | 16.72 ms |

Each run loaded the local 32-comment page once. Both produced the
same viewport hash (`d9a8f2c0`) and restored it after the drag. The
mouse test replayed 101 motions through virtio-input for each drag.
The gap measures time between window position updates in the guest.
It doesn't include monitor refresh. The [bundle](SMP.md#the-160-mhz-build)
contains the raw traces in `checks/x190fr.log` and `checks/x1ref.log`.

To collect the corresponding quad results, set `Q` to the extracted
bundle's absolute path. From the repository root, run

```sh
make -C kv260 linux-test LINUX_CORES=4
python3 kv260/tools/desktop-bench.py --tests "$Q/checks/x11-tests" \
    --kernel "$Q/vmlinux" --dtb "$Q/kv260.dtb" --disk "$Q/linux.img" \
    --emulator kv260/build/linux-test --ram 3072 --hd --core-time \
    --mapped --write-through --virtio-mouse --comments 32 \
    --only terminal --only drag --only browser-drag --timeout 86400
```

## Repeating the measurements

Build the simulator for the revision and clock being measured. Keep
the kernel, DTB, disk, input text and test binaries fixed between runs.
The text below has 150,714 bytes and 2,871 lines. The shell benchmark
checks the output of gzip, sort, wc and `dillo --version`. Dillo loads
its executable and libraries in this test. It doesn't render a page.

```sh
make -C kv260 linux-test LINUX_CLOCK_HZ=175000000
git show 6a0e8271:kv260/README.md > kv260/build/commands.txt
python3 kv260/tools/command-bench.py --text kv260/build/commands.txt \
    --kernel "$KERNEL" --dtb "$DTB" --disk "$DISK" \
    --profile kv260/build/commands.tsv
python3 kv260/tools/profile-report.py kv260/build/commands.tsv \
    --exact --start BEGIN --end END
```

Use [the musl benchmarks](../linux/musl/bench/README.md) for the
stream, row and direct I/O tests and [desktop-bench.py](tools/desktop-bench.py)
with `--only gears --frames 12` for GLX. Each shell timing is a sample.
Timer interrupts and console input can move short intervals, so repeat
close comparisons before drawing conclusions.
