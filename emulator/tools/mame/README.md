# MAME WikiReader checks

Scripts for comparing the MAME WikiReader (`mame/`, driver
`src/mame/openmoko/wikireader.cpp`) with wremu.  Every run boots the real
chain: FLASH from `samo-lib/mbr/make-flash.py`, Grifo as `kernel.elf`,
`init.app`.

`run.py` starts MAME headless (windowed, should a window open).  It boots
Epson's boot ROM, `WORK/roms/wikireader/s1c33e07_boot.bin` (or `BOOTROM`),
which `romdump/` dumps from a device, and by default `make-flash.py`'s
FLASH, built fresh for the run; `FLASH=stock` uses the device dump in
`WORK/roms/wikireader/flash_rev3.bin` and `FLASH=PATH` any image.  MAME
reports a checksum mismatch for anything but the dump.  `WORK` also holds
the card image `CARD`: a raw FAT or MBR image renamed `.hd` and padded to a
multiple of 1024 blocks, which MAME's SDHC model requires.
`SERIAL=terminal` lets a script type at the console; `LIMIT` is the host
time limit in seconds.  Extra arguments go to MAME, usually
`-autoboot_script` with one of:

| Script | Does |
| --- | --- |
| `console.lua` | captures console bytes (`CONSOLE`), snapshots and exits when `DONE` appears, else at `SNAP_AT` |
| `tap.lua` | taps `TAPS="x,y,t ..."` held `TAP_HOLD`, captures console, snapshots |
| `ubench.lua` | types `COMMAND` at the NSH prompt, exits when `DONE` appears |
| `trace.lua` | writes a debugger trace (`TRACE`) for `TRACE_FOR` seconds; needs `-debug -debugger none` |
| `rev.lua` | boots board revision `REV` (7: 32 MB, 8: 16 MB) |
| `power.lua` | panics, powers off with a key, powers on with the switch |
| `savestate.lua` | saves mid-boot, reloads, and compares the replayed console |
| `when.lua` | prints the guest time of each console line around a tap |
| `linux.lua` | drives a Linux boot as `linux/boot-test.sh` does: serial hush check, soft keyboard, 123 page, Search; writes the final LCD (`SCREEN`) |

`linux-test.py` is `linux/boot-test.sh` on MAME: it builds the boot test's
card from a fresh `linux.img` (`KERNEL` and `ROOTFS` as there), boots it with
`linux.lua` at the console's 115200 baud, and applies the script's own guest
checks, `check-sd.py` and `check-lcd.py`.  The script's `--- ... ---` lines
and MCLK latency stamps are wremu's instrumentation and are skipped.  The
2048-bit seed marker needs a fresh `linux.img`: the first boot spends the
build's seed, and later boots credit seedrng's 256-bit one.

`cmpscreen.py MAME.png WREMU.pgm` compares a snapshot with wremu's
`screen.pgm`, skipping MAME's crosshair; `pgm2png.py` converts the latter.
`tracediff.c` compares a wremu `-t` trace with a MAME trace, folding ext
prefixes, collapsing polling loops and resynchronising after each
divergence.
