# Making the KV260 C33 faster

The [desktop overview](OVERVIEW.md) describes the 190 MHz machine that
ran on the board. The following experiments use the same Linux guest in
Verilator. Vivado checks the clock and resource costs independently.
The board wasn't available for these tests.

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
* A stream of unaligned 16-byte copies can reuse a source line between
  iterations. Backward moves can subtract the next offset in the
  second lane. The L2 can overlap a full store with the following tag
  lookup. These changes work with existing guest binaries.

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
