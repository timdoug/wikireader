# TinyCC for the C33

TinyCC with an Epson C33 back end, which compiles C on the WikiReader itself:
the `tcc` command on NuttX (`nuttx/`, `apps/interpreters/tinycc`) and
`/usr/bin/tcc` on the Linux image (`linux/buildroot/external/package/tinycc`).
Both build the same port of the same upstream revision:

    revision               the upstream repository and commit
    patches/tinycc.patch   changes to upstream's files
    overlay/               new files: the back end (c33-gen.c, c33-link.c,
                           c33-run.c), its notes (README.c33.md) and tests

`overlay/README.c33.md` describes the back end and the two targets.

To change the port, edit NuttX's work tree (`nuttx/work/nuttx/tinycc`, made
by `nuttx/fetch.sh`) and write it back with `make -C nuttx update-port`,
which puts TinyCC's changes here. The Linux build reads them through
`linux/sync-trees.sh tinycc`. To move to a new upstream revision, change
`revision`, run `nuttx/fetch.sh --force` and fix any patch rejects there.

Tests: `tests/c33/run-abi.py` (in the work tree) checks the NuttX calling
convention against GCC's, and `linux/tcc-test.py` compiles and runs
`linux/tcc-tests/` on the Linux image, both from memory and as programs.
