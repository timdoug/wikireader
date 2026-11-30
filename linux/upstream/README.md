# Kernel fixes offered upstream

Changes from `../patches/` to shared kernel code, as mail-ready patch
series, and the reproducers that show each bug on in-tree targets:
QEMU's riscv64 `virt` machine with `nommu_virt_defconfig`, for the FDPIC
loader also QEMU's ColdFire `mcf5208evb`, and KUnit on riscv64 for DRM.
These runs are of mainline on RISC-V and m68k, not of the WikiReader, so
Grifo is not involved. The carried copies in `../patches/` have the same
code and descriptions, except mm-nommu-overlaps patch 2: the WikiReader
keeps exact aliases of one range in a process with `fixes/0029` and
copies private mappings that cannot share with `fixes/0046`, and
`devmem-test` maps a page of the test's own memory through `/dev/mem`,
so that patch isn't carried. The
WikiReader kernel built with them passes `../boot-test.sh`,
`../app-test.py`, `../debug/core-test.py`, `../x11/run.py` and the LTP
port regressions. The series are still unsent.

| Series | Base | Patch | Carried as | Bug |
|---|---|---|---|---|
| `kernel/mm-nommu-hotfixes/` | mainline | 1 | `fixes/0047` | a direct mapping that ends exactly at the top of the address space (the last page through `/dev/mem` on a 32-bit kernel before ab04945f91bc) gets `vm_end` 0; the region is freed while still in the region tree, which leaves a dangling pointer, and `CONFIG_DEBUG_NOMMU_REGIONS` hits `BUG()`. `mmap()` now fails it with `-ENOMEM`; found by reading the code, the check tested on the WikiReader; `Fixes: 8feae13110d6` and `Cc: stable@vger.kernel.org` |
| | | 2 | `fixes/0024` | `munmap(p, -p)` for an anonymous mapping at `p` returns 0, removes that VMA and every VMA above it from the Maple Tree without freeing them, and leaves the region at address 0; a second such call, by any unprivileged process, panics the kernel in `add_nommu_region()` with any configuration (with `CONFIG_DEBUG_NOMMU_REGIONS`, the first call does). Every range that wraps or ends at the top now fails with `-EINVAL`, which matches MMU kernels. Patch 1 keeps a direct mapping from ending there, so the `munmap()` change doesn't affect any mapping that `mmap()` creates, and the two go to stable together. `Fixes: 8feae13110d6` and `Cc: stable@vger.kernel.org`; meant for mm-hotfixes |
| | | 3 | `fixes/0049` | a `MAP_SHARED` mapping of a ramfs file whose pages are not adjacent gets the private copy made for a read-only private mapping in another process: writes never reach the file and change that private mapping, where the same request fails with `-ENODEV` without the copy; the request is tested with `VM_SHARED`, since v6.1 also sets `VM_MAYSHARE` on read-only private mappings; `Fixes: 8feae13110d6` and `Cc: stable@vger.kernel.org`; meant for mm-hotfixes |
| `kernel/mm-nommu/` | mainline + mm-nommu-hotfixes | 1 | `fixes/0042` | a ptraced process's read-only private mapping of a ramfs file WARNs (since fc4f4be9b527): the file's mmap hook is called for an empty VMA, and a private copy is made whatever it returns; the hook is now called only for mappings that may share, and the WARN stays for a hook that clears the sharing flags |
| | | 2 | `fixes/0045` | an anonymous mapping or private copy of a file beyond `MAX_PAGE_ORDER` WARNs in the page allocator, a panic with `panic_on_warn`; `Fixes: 8feae13110d6`, which made `do_mmap_private()` allocate pages by `get_order(len)` (an allocation-failure report then, a WARN since 72807a74c017) |
| | | 3 | `fixes/0023` | a `MAP_PRIVATE` mapping of `/dev/zero` fails with `-EINVAL` and a "kernel read not supported" warning (since 99f667352f6c and 4d03e3cc5982, which reached v5.10 on separate branches); made anonymous, which `mm/vma.c` also does on MMU kernels, with `MAP_UNINITIALIZED` cleared |
| | | 4 | `fixes/0048` | `munmap()` of an unmapped range fails with `-EINVAL`; it now returns 0 without the "munmap of memory not mmapped" message when the start is page aligned; an unaligned start still fails with the message |
| `kernel/mm-nommu-overlaps/` | mainline + both mm-nommu series | 1 | `fixes/0033` | a direct mapping at another region's start hits `BUG()` in `add_nommu_region()` (since 8feae13110d6), and with `CONFIG_DEBUG_NOMMU_REGIONS` any overlapping direct mapping hits `BUG()` in the validator, including the overlapping read-only mappings an FDPIC loader makes of a ramfs file's segments |
| | | 2 | | a VMA stored over the middle of another of the same process is freed twice at exit (any process; `BUG vm_area_struct: Object already free` with SLUB debugging), and one stored over another replaces it. Private mappings that would overlap get a copy, shared ones fail with `-EEXIST` (including the same shared file or shm segment twice), a copy under a stale direct mapping is allocated again, and `total_vm` is raised only once the VMA is registered |
| | | 3 | `fixes/0032` | `/dev/mem` mmap fails with two WARNs and `-EINVAL` since `/dev/mem` moved to `mmap_prepare` (ab04945f91bc); `Fixes:` tag and `Cc: <stable+noautosel@kernel.org>`, since a backport without patches 1 and 2 makes the `BUG()` and the overlaps reachable |
| `kernel/binfmt-elf-fdpic/` | mainline | 1 | `fixes/0031` | the FDPIC loader copies the argument image to the top of the NOMMU stack without checking that it fits, and writes below the allocation |
| | | 2 | `fixes/0022` | every piped FDPIC core dump ends with a `file->f_pos != offset` warning |
| `kernel/ipc-shm/` | mainline | 1 | `fixes/0021` | `shmat()` fails with `-ENODEV` on NOMMU (since b4caecd48005) |
| `kernel/drm-mono/` (RFC) | drm-misc-next | 1-2 | `features/0039`, `0040` | the panic screen and `drm_log` cannot draw in R1 or D1 |
| | | 3 | | KUnit tests for the panic screen at one bit a pixel |

The To and Cc lines come from `scripts/get_maintainer.pl --no-keywords`,
plus Greg Ungerer for NOMMU and FDPIC; the FDPIC series goes to Kees
Cook, the binfmt maintainer. Every `Fixes:` ID was checked against
mainline through GitHub's API, since the VM's clones are shallow and
`checkpatch.pl` reports them as unknown there. Beyond those reports,
`checkpatch.pl --strict` gives: mm-nommu-overlaps patch 1, two warnings
for the `BUG_ON()` checks added to the debug-only region validator,
which is built from `BUG_ON()` checks throughout; mm-nommu-hotfixes
patch 1, one check for the chained assignment `vma->vm_end =
region->vm_end = end`, an existing line whose right-hand side changed;
and the DRM test, a macro report
that the same file's existing mode list also gets. The other patches
are clean.

The series are generated against mainline 8d7fe9885c62
and drm-misc-next 2f50e0a0f9; all apply to mm-new 87cdbd9bd6 too.
mm-nommu-hotfixes is for mm-hotfixes and can be sent alone. mm-nommu,
for the next merge window, is based on it: its patches apply to mainline
alone, but patch 4 relies on mm-nommu-hotfixes patch 2 to fail a range
that wraps. mm-nommu-overlaps applies on top of both. Each later cover
letter lists the earlier patches as prerequisite patch IDs.

The patches don't carry a `Signed-off-by:`. Per
Documentation/process/coding-assistants.rst, the submitter adds it after
reviewing them, for example with `git format-patch --signoff` when the
series are regenerated from the `up/*` branches. Before sending, check
them again against the current trees, then send each directory with `git
send-email`.

The DRM series is an RFC because in-tree drivers don't gain anything from it yet:
the drivers that handle R1 do not implement `get_scanout_buffer`, and
those that list R1 as a plane format list XRGB8888 before it. Its user,
the WikiReader's LCD controller, is out of tree.

## How far the FDPIC stack fix is verified

`fixes/0031` is the largest change here, so the argument for it is
recorded in full. When the argument image is at most a quarter of the requested
stack, the allocation is unchanged, byte for byte; that covers ordinary
execs. A larger image raises the allocation to the image plus three
quarters of the requested size, so the allocation only grows, and
`bprm_stack_limits()` bounds the growth (128 KiB of strings plus the
pointer arrays). Each term of the estimate is an upper bound on what
`create_elf_fdpic_tables()` writes:

- the strings: exactly the span `transfer_args_to_stack()` copies;
- `ELF_PLATFORM` and `ELF_BASE_PLATFORM`;
- the executable's load map and, with an interpreter, the interpreter's;
- the auxiliary vector, which is built in `mm->saved_auxv`, so the size
  of that array is the ceiling;
- argc and the argv and envp arrays with their terminators;
- 64 bytes of alignment, against at most 51 used.

The sweep covers two ABIs: 64-bit little-endian with 4 KiB pages
(riscv64) and 32-bit big-endian with 8 KiB pages (ColdFire). Two points
are outside what the reproducers show:

- Real FDPIC binaries with an interpreter, and so the interpreter's load
  map term, run only on the WikiReader, in normal boots. Both QEMU
  machines load ordinary static PIE through `binfmt_elf_fdpic`. ARM
  Cortex-M FDPIC under `qemu-system-arm` would cover it, with an FDPIC
  toolchain and C library from Buildroot.
- The size is computed after `begin_new_exec()`, because the load maps
  are allocated there, so a refused exec kills the process instead of
  returning `E2BIG`. Only a corrupt `PT_GNU_STACK` size near the top of
  the address space reaches that path. A failure to allocate an
  over-large stack has always been reported at the same point.

## Other upstream candidates

From the review of all the carried kernel patches, these also change
shared code, and are not yet in this directory:

- `fixes/0029` and `fixes/0046`: the WikiReader's own rules for
  overlapping mappings in one process. Two identical shared mappings of
  one file share an address on NOMMU, and since the v6.1 Maple Tree
  conversion the second VMA replaces the first in the tree slot; on
  mainline 8d7fe9885c62, after one `munmap()`, `/proc/self/maps` no
  longer lists the mapping that is still in use, and the file, region
  and callback references of the replaced VMA leak. mm-nommu-overlaps
  patch 2 fixes that upstream by failing the second shared mapping with
  `-EEXIST` and giving a private one a copy. `0029` instead keeps both
  shared mappings, chained through a new `vm_area_struct` field, and
  `0046` copies a private read-only mapping inside a shareable region
  the process has mapped; together with `fixes/0028` (mlock), a
  `max_map_count` sysctl and `total_vm` accounting, they are
  WikiReader-specific and stay out of the series.
- `fixes/0041`: `drm_log` frees the scanout buffers when the first
  commit fails because userspace already holds DRM master, so the screen
  stays dark when userspace lets it go. It applies to drm-misc-next. A
  reproducer needs an MMU kernel with virtio-gpu, an init that takes DRM
  master before `drm_log` first runs, and a check of the plane state after
  master is dropped.
- `perf/0018` (VT devices registered on allocation) and `perf/0020` (FAT
  cluster-chain walk) change generic code and are measured only on the
  WikiReader; upstream they would need numbers from common hardware.
- `features/0025` to `0028` (NOMMU `madvise`, `msync` and `mlock`
  contracts) are for conformance on a maintenance-only part of the
  kernel, and `0028` alone is 539 lines.

## Reproducers (`nommu-qemu/`)

Freestanding static PIE programs without a libc run as `/init` from a
built-in initramfs, on two QEMU machines:

- `ARCH=riscv`: `virt` with `nommu_virt_defconfig` (64-bit, 4 KiB pages);
  the kernel command line names one test after `--`.
- `ARCH=m68k`: ColdFire `mcf5208evb` with `m5208evb_defconfig` (32-bit,
  big-endian, 8 KiB pages). This machine doesn't pass a command line, so the
  test is built into the kernel (`TEST=name` at build time, `stack` by
  default). The programs address data through a GOT, and `reloc.c`
  applies the `R_68K_RELATIVE` entries of the GOT at startup.

Each boot runs one test, prints `TEST-DONE` and restarts or powers off.

| Test | Patch | Stock mainline 8d7fe9885c62 | With the fixes |
|---|---|---|---|
| `bigmap` | 0045 | `WARNING: mm/page_alloc.c:5407`, `ENOMEM` | `ENOMEM`, no warning |
| `traced-map` | 0042 | `WARNING: mm/nommu.c:932`, mapping correct | mapping correct, no warning |
| `smallenv` | 0031 | riscv64: initial sp 4.4 KB below the 8 KiB stack mapping | sp inside the stack mapping |
| `bigenv` | 0031 | riscv64: hangs during the exec | sp inside the stack mapping |
| `sweep` | 0031 | riscv64: fails at an 8 KB environment, then a kernel oops and panic; ColdFire: a 32 KB environment into the 16 KiB minimum stack makes the kernel jump to 0x78787878 (the environment's `xxxx`) and panic | riscv64: 57 ok, 3 `E2BIG`; ColdFire: 60 ok |
| `stack` | 0031 | `smallenv`, `sweep` and `bigenv` in one boot | |
| `devmem` | 0032 | riscv64: two WARNINGs in `mm/util.c`, `EINVAL` | maps 0x80000000 and reads the Image header |
| `devmem-alias` | 0033 | riscv64: `EINVAL`; with `fixes/0032` (overlaps patch 3) but not overlaps patch 1, `kernel BUG at mm/nommu.c:490` and a panic, which is why patch 1 comes first | maps the other process's page and reads the page's data |
| `shm` | 0021 | `shmat()`: `ENODEV` | attaches; the segment holds what was written |
| `corepipe` | 0022 | `elf_core_dump: file->f_pos (0) != offset (1286144)`; ColdFire: `(778240)` | the same dump reaches `/corecat`, no warning |
| `munmap-hole` | 0024, 0048 | second `munmap()`: `EINVAL` and "munmap of memory not mmapped"; `munmap(q, -q)` for an anonymous mapping at `q`: 0, with `CONFIG_DEBUG_NOMMU_REGIONS` `kernel BUG at mm/nommu.c:457` | 0, without the "munmap of memory not mmapped" message; an unaligned start, a wrapping range, an unmapped range that ends exactly at the top and `munmap(q, -q)` give `EINVAL`, and `q` then unmaps |
| `munmap-exit` | 0024 | `/munmaptop` maps 16 anonymous pages at `q`, calls `munmap(q, -q)` and then `munmap(q, 16 pages)`, 64 times, checks each result, then exits; built without `CONFIG_DEBUG_NOMMU_REGIONS`, on riscv64 and ColdFire: in the first iteration `munmap(q, -q)` returns 0 and `munmap(q, 16 pages)` `EINVAL`, and the second `munmap(q, -q)` ends in `kernel BUG at mm/nommu.c:490` (ColdFire: `BUG: failure at mm/nommu.c:490/add_nommu_region()!`) and a panic | `munmap(q, -q)` `EINVAL` and `munmap(q, 16 pages)` 0 in all 64 iterations; on one boot each, `MemFree` after the exit was 32 kB below the value before on riscv64 and 16 kB below on ColdFire |
| `zero-private` | 0023 | `EINVAL`, "kernel read not supported for file /dev/zero" | maps 8 KiB of zeros, also with `MAP_UNINITIALIZED`; the log says whether the anonymous `MAP_UNINITIALIZED` control landed on the memory just released, and when it does it shows the old data, so the flag is in effect, and the `/dev/zero` mapping on that memory is still zeros |
| `shared-copy` | 0049 | riscv64 and ColdFire: `MAP_SHARED` and `PROT_WRITE` of the scattered two-page ramfs file alone: `ENODEV`; after a read-only private mapping of it, `/sharewrite` maps it shared and writable at the address of the private copy, writes `S`, and the file still reads `0` while the private mapping reads `S` | the shared mapping fails with `ENODEV`; the file and the private mapping are unchanged |
| `alias` | 0029 | both map; after one `munmap()`, the live mapping is missing from `/proc/self/maps` | the second `mmap()` fails with `EEXIST` (overlaps patch 2); the WikiReader keeps both with `fixes/0029` |
| `selfmap` | 0046 | maps; the case is not reached on QEMU | |
| `devmem-self` | overlaps 2 | `EINVAL` (`/dev/mem` unmappable) | `EEXIST`; the process's own page keeps its data and unmaps |
| `devmem-self-shared` | overlaps 2 | `EINVAL` | `EEXIST` through the region-sharing path, after `/devmapper` maps the same page; with the overlap check only on the direct path, the mapping wrongly succeeds |
| `devmem-span` | overlaps 2 | `EINVAL` | `EEXIST` for a range whose first VMA shares the region and whose second is the process's own page; checking only the first VMA lets it succeed, and the own page then fails to unmap with `EINVAL` |
| `direct-file` | overlaps 1, 2 | pages [0,2) and then [1,5) of a contiguous ramfs file, read-only and private: with `CONFIG_DEBUG_NOMMU_REGIONS`, `kernel BUG at mm/nommu.c:457` | the second mapping is a separate copy holding pages 1-4; refusing every overlap (an earlier version) gives `EEXIST` |
| `devmem-grow` | overlaps 2 | `EINVAL` | one page of `/dev/mem`, then two from the same offset: the second fails with `EEXIST` |
| `devmem-stale` | overlaps 2 | `EINVAL` | an anonymous mapping of memory that a stale `/dev/mem` mapping covers gets other memory; failing that allocation (an earlier version) gives `EEXIST` |
| `interior` | overlaps 2 | pages [0,5) of a contiguous ramfs file, then page 1, both read-only and private, and `/interior` exits: `WARNING: fs/open.c:1539` in `filp_flush` and `WARNING: fs/file.c:36` (file reference count); with SLUB debugging, `BUG vm_area_struct (...): Object already free` from `object_err` first, on riscv64 and ColdFire | the second mapping is a copy, and the exit doesn't log a warning, also with SLUB debugging |
| `overlaps` | overlaps 2 | `interior`, then pages [0,5) private again, the file shared over the private mappings, and pages [0,2) of a second file shared twice: every mapping succeeds at an address inside an earlier one | the private ones get copies, the two shared ones fail with `EEXIST`, and the exit doesn't log a warning |
| `mm` | all three mm series | `bigmap`, `traced-map`, `devmem`, `devmem-alias`, `devmem-self`, `devmem-self-shared`, `devmem-span`, `zero-private`, `munmap-hole`, `munmap-exit`, `shared-copy`, `direct-file`, `devmem-grow` and `devmem-stale` in one boot; on riscv64: four WARNINGs, the `/dev/zero` read warning, five `munmap` messages, then `kernel BUG at mm/nommu.c:457` in `munmap-hole` | every result correct, no warnings, on both machines |
| `mm-send` | mm-nommu-hotfixes, mm-nommu | `bigmap`, `traced-map`, `zero-private`, `munmap-hole`, `munmap-exit` and `shared-copy` in one boot: two WARNINGs, the `/dev/zero` read warning and four `munmap` messages, then on riscv64 `kernel BUG at mm/nommu.c:457` at `munmap(q, -q)`, and on ColdFire a fifth `munmap` message when `q` no longer unmaps, then `kernel BUG at mm/nommu.c:457` in `munmap-exit` | every result correct, no WARNING or BUG, one `munmap` message (for the unaligned start), on mainline with the two mm-nommu series |

`sweep` execs `stack-victim`, linked with PT_GNU_STACK sizes of 8 KiB,
64 KiB and 0 (the 128 KiB default), with environments from 2 bytes to the
128 KiB argument limit and with 1000 to 60000 tiny argv or envp entries,
where the pointer arrays make up most of the image. Each exec passes if
the whole image is inside the stack mapping and the room below the stack
pointer is at least min(size - image, size - size / 4), with the size
raised to two pages and rounded to a page. `E2BIG` marks a layout over the
argument limit, refused before loading.

With all the series applied, the tests don't log any warnings. The
earlier rows were first measured on v7.4-rc3 and give the same results
on 8d7fe9885c62, with moved line numbers.

ColdFire is built for one test at a time, so `mm` runs the tests of
the three mm series in one boot there, and `mm-send` the tests of the
two mm-nommu series. Two of them differ on ColdFire: `bigmap` maps
16 MiB, twice the largest block with 8 KiB pages, and `devmem` maps the
second page of `/holder`'s two, since the kernel image header it reads
on riscv64 is RISC-V's. NOMMU m68k takes the `mmap2` offset in
`PAGE_SIZE` units, 8 KiB, which `sys.h` allows for.

All runs since the overlap check was added use `CONFIG_DEBUG_NOMMU_REGIONS`
and `CONFIG_MMAP_ALLOW_UNINITIALIZED`; `zero-private` first shows that an
anonymous `MAP_UNINITIALIZED` mapping keeps the old data, then that
`/dev/zero` with the flag is still zeros. Three cases of the series are
verified by inspection, not by these reproducers: an unaligned direct
(XIP) mapping, which needs ROMFS on MTD; a direct mapping above `TASK_SIZE`
on NOMMU SuperH; and a direct `mmap()` whose end wraps, since the wrap
case of `munmap-hole` calls `munmap()`. The last is exercised on the
WikiReader, where `devmem-test` maps the top page of `/dev/mem` and gets
`ENOMEM` from the same check (`fixes/0047`, mm-nommu-hotfixes patch 1).

In the `wr-linux` VM, with `gcc-riscv64-linux-gnu`, `gcc-m68k-linux-gnu`
and `qemu-system-misc` installed and a mainline tree in `$tree`:

    linux/upstream/nommu-qemu/run.sh build $tree $out
    linux/upstream/nommu-qemu/run.sh test $out bigmap
    ARCH=m68k TEST=stack linux/upstream/nommu-qemu/run.sh build $tree $out
    ARCH=m68k linux/upstream/nommu-qemu/run.sh test $out stack

`build` merges `nommu.config` and `nommu-$ARCH.config` over the
defconfig, checks that every line of the fragment survives
`olddefconfig`, and installs the kernel's UAPI headers for the programs'
system call numbers. `test` writes the whole console log to
`$out/TEST.log` and prints the key lines.
`EXTRA_CONFIG=file` merges one more fragment for a single build, and a
later setting of a symbol replaces an earlier one. The stock
`munmap-exit` runs used `# CONFIG_DEBUG_NOMMU_REGIONS is not set`, and
the SLUB debugging runs of `interior` used:

    # CONFIG_SLUB_TINY is not set
    CONFIG_SYSFS=y
    CONFIG_SLUB_DEBUG=y
    CONFIG_SLUB_DEBUG_ON=y

The DRM tests run under KUnit:

    ./tools/testing/kunit/kunit.py run --arch=riscv \
        --cross_compile=riscv64-linux-gnu- \
        --kunitconfig=drivers/gpu/drm/tests "drm_panic_helper*"

With the series, all 46 cases pass; without patch 1, the eight cases
that draw into a mapped one-bit buffer fail.
