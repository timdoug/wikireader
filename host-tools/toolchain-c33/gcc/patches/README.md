# GCC patches

Applied by `../rebuild.sh` and `../build.sh`, through
`../../tools/prepare-source.sh`, in number order across the directories, to
a tree made afresh from the tarball whenever they or the tree change.

- `fixes/`: corrections to GCC that stand on their own: nested ICE
  diagnostics, the analyzer's model of a direct global `errno`,
  restricting ARM's FDPIC EH encodings to ARM, FDPIC's `dl_phdr_info`
  load map in libgcc's unwind-table discovery, libstdc++'s generic
  locale model taking `C.UTF-8` as `C`, reorg's exchange of
  `CROSSING_JUMP_P` between two jumps that exchange targets, and the
  address of the last, overlapping piece of a copy by pieces with
  post-increment addresses.
- `port/`: the C33 port's changes to shared code: C33 FDPIC beside FRV's
  and Blackfin's in libgcc's unwind-table discovery; `config.sub`; the
  target in `config.gcc` and libgcc's `config.host`; configure's answer to
  the exception-table GC probes for C33 FDPIC; the C33 in the manual; the
  testsuite's per-target expectations; the `c33mmu-*-linux*` target,
  for the extended core's C33 Linux ELF ABI (`../ABI.md`); the
  alignment of 8-byte `_Atomic` members of records; and the directory of
  the C33 in libatomic.

The generated `gcc/configure` carries a hunk matching `configure.ac`'s,
edited by hand; a submission regenerates it with autoconf 2.69.

crtstuff's use of `PT_GNU_EH_FRAME` with musl is the target's own
choice, in `config/c33/linux.h`, beside its `CRT_GET_RFIB_DATA`.
