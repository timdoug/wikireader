# Kernel fixes offered upstream

Changes from `../patches/` to shared kernel code, as mail-ready patch
series, and the reproducers that show each bug on in-tree targets: QEMU's
riscv64 `virt` machine with `nommu_virt_defconfig`, for the FDPIC loader
also QEMU's ColdFire `mcf5208evb`, and KUnit on riscv64 for DRM. These
runs are of mainline on RISC-V and m68k, not of the WikiReader, so Grifo
is not involved. The carried copies in `../patches/` have the same code
and descriptions, except `fixes/0047`: the WikiReader keeps exact aliases
of one range in a process with `fixes/0029`, and its `devmem-test` maps a
page of its own memory through `/dev/mem`, so its copy of mm-nommu patch 2
keeps only the wrap check. The WikiReader kernel built with them passes
`../boot-test.sh`, `../app-test.py`, `../debug/core-test.py`,
`../x11/run.py` and the LTP port regressions. The series are still
unsent.

| Series | Base | Patch | Carried as | Bug |
|---|---|---|---|---|
| `kernel/mm-nommu/` | mainline | 1 | `fixes/0033` | a direct mapping at another region's start hits `BUG()` in `add_nommu_region()` (since 8feae13110d6), and with `CONFIG_DEBUG_NOMMU_REGIONS` any overlapping direct mapping hits `BUG()` in the validator |
| | | 2 | `fixes/0047` (wrap check only) | a mapping over the process's own mapping of another region replaces its VMA in the Maple Tree, now `-EEXIST`; a direct mapping that ends at the top wraps `vm_end`, now `-ENOMEM` |
| | | 3 | `fixes/0032` | `/dev/mem` mmap fails with two WARNs and `-EINVAL` since `/dev/mem` moved to `mmap_prepare` (ab04945f91bc) |
| | | 4 | `fixes/0042` | a ptraced process's read-only private mapping of a ramfs file WARNs on the private-copy fallback (since b6b7a8faf05c) |
| | | 5 | `fixes/0045` | a private mapping beyond `MAX_PAGE_ORDER` WARNs in the page allocator |
| | | 6 | `fixes/0023` | a `MAP_PRIVATE` mapping of `/dev/zero` fails with `-EINVAL` and a "kernel read not supported" warning (since 99f667352f6c); made anonymous, which `mm/vma.c` also does on MMU kernels, with `MAP_UNINITIALIZED` cleared |
| | | 7 | `fixes/0024` | `munmap()` of a range with no mapping fails with `-EINVAL` and a log message |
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
`checkpatch.pl --strict` gives: mm-nommu patch 1, two warnings for the
`BUG_ON()` checks added to the debug-only region validator, which is
built from `BUG_ON()` checks throughout; mm-nommu patch 2, one check for
the chained assignment `vma->vm_end = region->vm_end = end`, an existing
line whose right-hand side changed; and the DRM test, a macro report
that the same file's existing mode list also gets. The other patches
are clean.

The series were generated on 2026-11-24 against mainline 8d7fe9885c62
and drm-misc-next 2f50e0a0f9; all apply to mm-new 87cdbd9bd6 too.
Before sending, check them again against the current trees, then send
each directory with `git send-email`.

The DRM series is an RFC because in-tree drivers don't gain anything from it yet:
the drivers that handle R1 do not implement `get_scanout_buffer`, and
those that list R1 as a plane format list XRGB8888 before it. Its user,
the WikiReader's LCD controller, is out of tree.

## How far the FDPIC stack fix is verified

`fixes/0031` is the largest change here, so its argument is recorded in
full. When the argument image is at most a quarter of the requested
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

- `fixes/0029`: two identical shared mappings of one file share an
  address on NOMMU, and since the v6.1 Maple Tree conversion the second
  VMA replaces the first in its tree slot. The `alias` test shows it on
  mainline 8d7fe9885c62: after one `munmap()`, `/proc/self/maps` no
  longer lists the mapping that is still in use, and the replaced VMA's
  file, region and callback references leak. The carried fix chains the
  aliases through a new `vm_area_struct` field, depends on `fixes/0028`
  (mlock), and bundles a `max_map_count` sysctl and `total_vm`
  accounting; for upstream it needs a design the mm maintainers would
  accept for one more VMA field, and splitting.
- `fixes/0046`: a private read-only mapping inside a shareable region the
  same process has mapped fails with `-ENOMEM`. It builds on `0029`'s
  rules, and the `selfmap` test does not reach it on QEMU, where `/init`
  is loaded as one writable copy; a reproducer needs a read-only private
  mapping of a file with a smaller one inside it.
- `fixes/0041`: `drm_log` frees its scanout buffers when its first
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

Freestanding static PIE programs, with no libc, run as `/init` from a
built-in initramfs, on two QEMU machines:

- `ARCH=riscv`: `virt` with `nommu_virt_defconfig` (64-bit, 4 KiB pages);
  the kernel command line names one test after `--`.
- `ARCH=m68k`: ColdFire `mcf5208evb` with `m5208evb_defconfig` (32-bit,
  big-endian, 8 KiB pages). This machine doesn't pass a command line, so the
  test is built into the kernel (`TEST=name` at build time, `stack` by
  default). The programs address data through a GOT, and `reloc.c`
  applies its `R_68K_RELATIVE` entries at startup.

Each boot runs its test, prints `TEST-DONE` and restarts or powers off.

| Test | Patch | Stock mainline 8d7fe9885c62 | With the fixes |
|---|---|---|---|
| `bigmap` | 0045 | `WARNING: mm/page_alloc.c:5407`, `ENOMEM` | `ENOMEM`, no warning |
| `traced-map` | 0042 | `WARNING: mm/nommu.c:932`, mapping correct | mapping correct, no warning |
| `smallenv` | 0031 | riscv64: initial sp 4.4 KB below the 8 KiB stack mapping | sp inside the stack mapping |
| `bigenv` | 0031 | riscv64: hangs during the exec | sp inside the stack mapping |
| `sweep` | 0031 | riscv64: fails at an 8 KB environment, then a kernel oops and panic; ColdFire: a 32 KB environment into the 16 KiB minimum stack makes the kernel jump to 0x78787878 (the environment's `xxxx`) and panic | riscv64: 57 ok, 3 `E2BIG`; ColdFire: 60 ok |
| `stack` | 0031 | `smallenv`, `sweep` and `bigenv` in one boot | |
| `devmem` | 0032 | riscv64: two WARNINGs in `mm/util.c`, `EINVAL` | maps 0x80000000 and reads the Image header |
| `devmem-alias` | 0033 | riscv64: `EINVAL`; with `fixes/0032` (mm patch 3) but not mm patch 1, `kernel BUG at mm/nommu.c:490` and a panic, which is why patch 1 comes first | maps the other process's page and reads the page's data |
| `shm` | 0021 | `shmat()`: `ENODEV` | attaches; the segment holds what was written |
| `corepipe` | 0022 | `elf_core_dump: file->f_pos (0) != offset (1286144)`; ColdFire: `(778240)` | the same dump reaches `/corecat`, no warning |
| `munmap-hole` | 0024 | second `munmap()`: `EINVAL` and "munmap of memory not mmapped" | 0; an unaligned start and a wrapping range still `EINVAL` |
| `zero-private` | 0023 | `EINVAL`, "kernel read not supported for file /dev/zero" | maps 8 KiB of zeros, also with `MAP_UNINITIALIZED` on memory an anonymous `MAP_UNINITIALIZED` mapping shows is not cleared |
| `alias` | 0029 | after one `munmap()`, the live mapping is missing from `/proc/self/maps` | unchanged: `0029` is not in a series |
| `selfmap` | 0046 | maps; the case is not reached on QEMU | |
| `devmem-self` | mm 2 | `EINVAL` (`/dev/mem` unmappable) | `EEXIST`; the process's own page keeps its data and unmaps |
| `devmem-self-shared` | mm 2 | `EINVAL` | `EEXIST` through the region-sharing path, after `/devmapper` maps the same page; with the overlap check only on the direct path, the mapping wrongly succeeds |
| `devmem-span` | mm 2 | `EINVAL` | `EEXIST` for a range whose first VMA shares the region and whose second is the process's own page; checking only the first VMA lets it succeed, and the own page then fails to unmap with `EINVAL` |
| `mm` | mm 1-7 | `bigmap`, `traced-map`, `devmem`, `devmem-alias`, `devmem-self`, `devmem-self-shared`, `devmem-span`, `zero-private` and `munmap-hole` in one boot; on riscv64 and on ColdFire: four WARNINGs, the `/dev/zero` read warning and three `munmap` messages | every result correct, no warnings, on both machines |

`sweep` execs `stack-victim`, linked with PT_GNU_STACK sizes of 8 KiB,
64 KiB and 0 (the 128 KiB default), with environments from 2 bytes to the
128 KiB argument limit and with 1000 to 60000 tiny argv or envp entries,
where the pointer arrays make up most of the image. Each exec passes if
the whole image is inside the stack mapping and the room below the stack
pointer is at least min(size - image, size - size / 4), with the size
raised to two pages and rounded to a page. `E2BIG` marks a layout over the
argument limit, refused before loading.

With all three series applied, the tests don't log any warnings. The
earlier rows were first measured on v7.4-rc3 and give the same results
on 8d7fe9885c62, with moved line numbers.

ColdFire is built for one test at a time, so `mm` runs the mm-nommu
tests in one boot there. Two of them differ on ColdFire: `bigmap` maps
16 MiB, twice the largest block with 8 KiB pages, and `devmem` maps the
second page of `/holder`'s two, since the kernel image header it reads
on riscv64 is RISC-V's. NOMMU m68k takes the `mmap2` offset in
`PAGE_SIZE` units, 8 KiB, which `sys.h` allows for.

All runs since mm-nommu patch 2 was added use `CONFIG_DEBUG_NOMMU_REGIONS`
and `CONFIG_MMAP_ALLOW_UNINITIALIZED`; `zero-private` first shows that an
anonymous `MAP_UNINITIALIZED` mapping keeps the old data, then that
`/dev/zero` with the flag is still zeros. Three cases of the series are
verified by inspection, not by these reproducers: an unaligned private
XIP mapping, which needs ROMFS on MTD; a direct mapping above `TASK_SIZE`
on NOMMU SuperH; and a direct `mmap()` whose end wraps, since the wrap
case of `munmap-hole` calls `munmap()`. The last is exercised on the
WikiReader, where `devmem-test` maps the top page of `/dev/mem` and gets
`ENOMEM` from the same check (`fixes/0047`).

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

The DRM tests run under KUnit:

    ./tools/testing/kunit/kunit.py run --arch=riscv \
        --cross_compile=riscv64-linux-gnu- \
        --kunitconfig=drivers/gpu/drm/tests "drm_panic_helper*"

With the series, all 46 cases pass; without patch 1, the eight cases
that draw into a mapped one-bit buffer fail.
