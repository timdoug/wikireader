# Performance of the KV260 C33 machine

The machine has four C33 CPUs at 160 MHz with 128 KiB of instructions and
128 KiB of data in the private caches of each CPU, a shared 1 MiB L2 and up
to 3 GiB of DDR4. [SMP.md](SMP.md) describes the memory system. The numbers
below come from the machine in Verilator, where the DDR model has a 240 ns
read latency.

## The core

* The processor can issue two 16-bit words together. A second integer lane
  works alongside a load, store or ALU operation, with separate register
  reads, arithmetic, result port and forwarding. Dependencies, faults and
  delay slots restrict which words can pair.
* Decode combines common dependent operations: scaling an array index and
  adding the base, a compare with a conditional jump, a load or store with a
  conditional jump, and a compare that starts while the load is in flight.
  A predicted return lets the following instruction start while the return
  address is checked in memory.
* A 2,048-entry target table can start a fetch before decode has calculated
  the destination. Decode checks the full address. A stale entry costs a
  retry, and a fault on the discarded path can't reach the guest. Two banks
  of direction counters track the two halfwords in a fetch independently.
* The branch history and target tables are in block RAM. A stale target
  redirects fetch through the normal branch resolution path.

## Linux workloads

The shell benchmark runs a gzip pipeline, a sort pipeline and
`dillo --version` in turn (the sequential mix), then four copies of BusyBox
gzip at once, on a 256 MiB guest.

| Workload | Clocks | Guest time |
| --- | ---: | ---: |
| Four concurrent gunzips | 5,272,381 | 32.95 ms |
| Sequential shell mix | 32,210,781 | 201.32 ms |
| `dillo --version` in the mix | | 111.92 ms |

The four gunzips finish 3.32 times as fast with four CPUs online as with
one. [Scaling](SMP.md#scaling) has the measurements at one, two and four
CPUs. The Dillo command measures startup and library loading. It doesn't
paint a page.

[smp-bench](SMP.md#measuring-throughput) splits a fixed batch of work among
threads pinned to separate CPUs. Reads can hit independently in the private
caches, but all writes use one shared store port, so image decoding scales
better than copies of small hot buffers.

## Repeating the measurements

Keep the kernel, DTB, disk, input text and test binaries fixed between runs.
The text below has 150,714 bytes and 2,871 lines. The shell benchmark
checks the output of gzip, sort, wc and `dillo --version`.

```sh
make -C kv260 linux-test
git show 6a0e8271:kv260/README.md > kv260/build/commands.txt
python3 kv260/tools/command-bench.py --parallel --text kv260/build/commands.txt \
    --kernel "$KERNEL" --dtb "$DTB" --disk "$DISK" \
    --profile kv260/build/commands.tsv
python3 kv260/tools/profile-report.py kv260/build/commands.tsv \
    --exact --start BEGIN --end END
```

[desktop-bench.py](tools/desktop-bench.py) measures the desktop: Dillo page
loading and scrolling, window dragging, xterm output and GLX gears. Run it
with `--hd` for 1920×1080.

```sh
python3 kv260/tools/desktop-bench.py --tests "$TESTS" \
    --kernel "$KERNEL" --dtb "$DTB" --disk "$DISK" \
    --emulator kv260/build/linux-test --ram 3072 --hd --core-time \
    --mapped --write-through --virtio-mouse --comments 32 \
    --only terminal --only drag --only browser-drag --timeout 86400
```

Use [the musl benchmarks](../linux/musl/bench/README.md) for the stream,
row and direct I/O tests. Each shell timing is a sample. Timer interrupts
and console input can move short intervals, so repeat close comparisons
before drawing conclusions.
