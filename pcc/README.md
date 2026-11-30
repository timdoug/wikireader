# PCC for the C33

The Portable C Compiler with an Epson C33 back end, which compiles C on the
WikiReader itself: `/usr/bin/pcc` on the Linux image
(`linux/buildroot/external/package/pcc`), with GNU `as` and `ld` from
`c33-binutils` and the headers and start files from `wr-devfiles`.

    revision            the upstream repository and commit
    patches/pcc.patch   changes to upstream's files
    overlay/            new files: the back end, arch/c33/

PCC has lived on GitHub (PortableCC/pcc) since its CVS server went
offline. `linux/fetch.sh` clones it into the VM and
`linux/sync-trees.sh pcc` makes that tree the revision plus this directory.

## The back end

`arch/c33/` follows the calling convention of GCC's `c33-linux-musl`
(`host-tools/toolchain-c33/gcc/ABI.md`) and its FDPIC data model:

- Arguments go in `%r6`-`%r9`, a 64-bit value in the next two with no
  even-pair rule, a double that would start in `%r9` on the stack; a
  structure of 1, 2, 4 or 8 bytes in registers, any other by value on the
  stack. Anonymous arguments are on the stack, after a copy of the last
  named one. Results come back in `%r4` (`%r4:%r5`), or through a hidden
  pointer in `%r6`.
- Data a file defines is reached from `%r15` through `doff_hi`/`doff_lo`
  ext prefixes, and its address formed by `ext; ext; add %rd,%r15`. Every
  other address -- extern data, string literals, function descriptors
  (`funcdesc`) -- comes from a word in `.data`. `%r15` is reloaded from the
  frame after a call that can enter another module.
- The frame pointer is virtual: frame references become unsigned
  displacements from `%sp`, which moves only in the prologue and epilogue.
  Outgoing stack arguments go at the bottom of the frame.
- The C33 has no floating point or divide instruction: floating point,
  integer division and 64-bit division and variable shifts become libgcc
  calls in pass 1 (`local.c`), and are register-allocated as calls.
- gas does not relax branches, so a function's assembly is collected and
  each branch made the 2-byte form when its target is in reach even with
  every instruction between at its largest (`local2.c`).

## Testing

`linux/cc-test.py --cc pcc` compiles and runs `linux/cc-tests/` with the
image's `pcc` in wremu, through Grifo. The calling convention was checked
against GCC with the four caller/callee combinations of
`tinycc/overlay/tests/c33/abi-*.c`, and the compiler against TinyCC's
`tests/tests2` suite (81 programs pass; most of the rest use VLAs, TLS,
other targets' assembly or GNU extensions PCC does not have).

Unsupported: variable-length arrays, `alloca`, thread-local storage,
`__builtin_return_address`, and the C++ front end.
