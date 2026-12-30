# THERE ARE EXACTLY TWO ENVIRONMENTS. NEVER MIX THEM

| | Classic C33 | C33ext |
| --- | --- | --- |
| Machine | The original WikiReader (S1C33E07), strictly hardware compatible, and the Tang Primer 20K and OneChipBook-12 implementations of it | KV260 and everything we control: MMU, SMP, FPU, unaligned accesses, anything we add |
| Can the hardware change? | Never | Yes, whenever that is useful |
| Compiler | `c33-epson-elf`, `c33-linux-musl`, `-mc33pe` | `c33mmu-*`, `-mc33mmu`, clang `--target=c33mmu-*` |
| Kernel | no-MMU, FDPIC, started by Grifo | MMU, ELF, built with the c33mmu compiler |
| Emulator | `wremu` | `wremu-kv260`, `qemu-c33` |

Before a build, a flag or a code change, name the environment and use only
that column. A classic compiler or format in C33ext work is a bug: fix it
at the source, and don't write a wrapper around it.

The MMU kernel runs classic FDPIC binaries. Keep that: the atomics emulation,
the TLS page, the FDPIC loader and the CPU pinning are features.

C33ext has NO backward compatibility with earlier versions of C33ext. We own
all of it, and only the current state exists. Never keep, support, test or
ask about old C33ext builds, kernels, binaries, bitstreams or fallback paths.
When C33ext changes, everything on it changes with it.

# NEVER BYPASS GRIFO

Everything on the WikiReader runs through Grifo, so every emulator run does
too: the real MBR flash (`samo-lib/mbr/make-flash.py`), Grifo as
`kernel.elf`, `init.app`, and the application named in `init.ini`.  That holds
for regression tests, timings, profiles and one-off checks alike.

Never boot an application or kernel directly: not through NuttX's
`make_boot_fixture.py`, not through the file loader, not through a direct ELF.
That path runs at the 48 MHz reset clock instead of Grifo's 60 MHz, clocks
the card at 12 MHz instead of 15, and skips Grifo's hardware setup, so its
numbers and behaviour are not the product's.  A script that already does it
is not a reason to use it; move the script onto Grifo.

Launcher-path tools: `linux/boot-test.sh`, `linux/app-test.py`;
`linux/ask-app.py`
(types commands on the serial shell and powers off).
