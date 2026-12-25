# Kernel patches

Applied by `fetch.sh` in number order across the directories, since a later
patch may build on an earlier one. The directories say what each is:

- `arch/`: the C33 architecture and its SoC and board drivers, the device
  tree vendor prefix and the syscall table entry. The port itself.
- `fixes/`: corrections to shared kernel code -- no-MMU memory management,
  FDPIC loading and core dumps, no-MMU private copies too large for any block, `/dev/zero`, DRM's log
  client giving up its buffers -- that stand
  on their own, independently of C33.
- `features/`: optional generic features: no-MMU memory locking, `msync`
  and `madvise` contracts, one-bit drawing for DRM's panic screen and log
  client.
- `perf/` covers lazy VT device registration and the FAT cluster-chain
  walk measured in `../README.md`. Patch 0051 also lets the C33 MMU port
  clear page descriptors with inline word stores. GCC can remove stores
  to fields that `__init_single_page` immediately assigns. With 256 MiB
  of guest RAM, this reduced boot through the first shell command from
  61.26 to 58.52 million clocks in the KV260 Verilator model at 140 MHz.
  Patch 0052 lets C33 map fewer neighbouring pages on sparse faults in
  executable files. See the [mapping benchmarks](../musl/bench/README.md#mapping-executable-pages)
  for the tradeoff between sparse accesses and sequential scans.
  Patch 0053 lets a highmem C33 kernel try directly mapped RAM for file
  and tmpfs pages while over half the normal zone is free. This first
  attempt skips reclaim and reserves. The original allocation is the
  fallback, and anonymous mappings still use high memory first.
  Patch 0056 reads aligned device-tree words with a word load and a
  byte swap on C33 MMU. Unaligned data still takes the byte path.
  On the KV260 Verilator model with 256 MiB of RAM, boot through
  `starting pid 33` took 29.79 million clocks, down from 30.23 million
  with the same kernel string routines.
