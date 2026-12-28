# Open firmware for the Primer 20K Dock BL702

The Tang Primer 20K Dock carries a Bouffalo BL702C-A0 (U1) as the USB
JTAG and USB serial bridge to the FPGA. Sipeed ships it with closed firmware
that emulates an FTDI FT2232. This directory builds open firmware for it and
flashes it with open tools only:

- **Firmware:** [bl616_dirtyjtag](https://github.com/pepijndevos/bl616_dirtyjtag)
  (MIT): DirtyJTAG protocol version 2 (openFPGALoader, UrJTAG) plus a
  CDC-ACM serial port bridged to UART1, the FPGA console. The Dock wiring
  matches the Tang Nano 9K table in that project (schematic
  Tang_Primer_20K-Dock_3709, page 2).
- **Flasher:** `flasher/`, a RAM program that the mask ROM loads. It
  replaces the closed `eflash_loader` blob that blisp and the Bouffalo tools
  upload, and implements the ROM command set over CDC-ACM.
- **Host tools:** `tools/bl702_flash.py` (ROM query, flasher load, backup,
  write, reset), `tools/bl702_header.py` (boot header, replacing the closed
  `bflb_fw_post_proc`), `tools/rom_refs.py` (lists calls into the mask ROM).

Both images build with `CONFIG_ROMAPI=n`, so every instruction after the
boot ROM jumps to the image comes from source compiled here; `build.sh` fails if an
image references the ROM.

## Layout

| Path | Contents |
|---|---|
| `revisions` | pinned upstream revisions (Bouffalo SDK v2.3.41, bl616_dirtyjtag, picolibc 1.8.12) |
| `fetch.sh` | clones them into the work tree, applies `patches/`, copies `overlay/` |
| `patches/bouffalo_sdk.patch` | PKA blob made optional, the stale non-ROM BL702 code ported to the current flash and eFuse drivers, the BL702 RAM linker script brought up to date with the startup code (system RAM data, EM size symbol, SYSINIT records in code memory instead of a 512 MB gap in the binary), `_ssize_t` and `_off_t` in the C library glue replaced with `ssize_t` and `off_t`, since picolibc 1.8.12 renamed them |
| `patches/bl616_dirtyjtag.patch` | packets queued by the USB interrupt and run by a task, so USB reception overlaps the JTAG shifting; an OUT endpoint left unarmed has its DONE interrupt masked (on the BL702 every NAKed packet sets DONE, which the driver completed again with stale data); TCK half periods timed with `mcycle` against the CPU clock from `Clock_System_Clock_Get()` (`bflb_clk_get_system_clock()` returns 0 on the BL702), so TCK stays at or below the requested frequency; bit loop in TCM, TDI set in the store that drops TCK, TDO read only when kept; CDC line coding honoured (the console runs at 57600), host-to-UART ring drained by the UART task with the endpoint NAKed when full, shadow register for the JTAG pins, TCK claimed right after `board_init()` |
| `overlay/bl616_dirtyjtag/defconfig` | `CONFIG_ROMAPI=n`, FreeRTOS and CherryUSB as Kconfig symbols |
| `flasher/` | the RAM flasher |
| `tools/` | host tools |
| `sim/` | simulations that run without a board |

Generated files stay out of the repository: the work tree defaults to
`/tmp/bl702-fw` (set `BL702_WORK` to move it).

## Build

Needs `riscv64-unknown-elf-gcc` (Homebrew `riscv-gnu-toolchain`), CMake, GNU
Make 4 (Homebrew `make`, run as `gmake`) and Meson. The SDK is written for a
GCC with picolibc as the default C library; `build.sh` builds picolibc for
rv32imafc/ilp32f and passes `--specs=picolibc.specs` to the SDK builds.

    bl702/fetch.sh          # BL702_GIT_MIRROR_DIR=DIR copies DIR/<name> clones instead
    bl702/build.sh          # -> $BL702_WORK/out/dirtyjtag_bl702_flash.bin
                            #    $BL702_WORK/out/bl702_flasher_bl702.bin

`SOURCE_DATE_EPOCH` defaults to the last commit, so a clean rebuild is
byte-identical.

## Simulate

    bl702/sim/build.sh
    bl702/sim/test.sh

`test.sh` checks the flasher SHA-256 against hashlib, runs the CDC bridge
against a 57600 8N1 console model (upstream fails, the patched code
passes), runs the real openFPGALoader from `rtl/build/tools` through a
libusb interposer into `dirtyjtag.c` and `jtag_gpio.c` against a GW2A-18 TAP
model (`--detect`, then a bit-exact SRAM load of `rtl/build/primer-display.fs`),
and flashes through a ROM model into the real `isp.c` on a pseudo-terminal.
The USB model includes a BL702 silicon behaviour: a packet that reaches an
unarmed endpoint with DONE unmasked completes the OUT transfer again with
the previous length.
The SDK drivers themselves (clocks, flash controller, USB) run only on
silicon.

## Flash

Hold SW1 (702-BOOT, GPIO28) while plugging in the Dock debug USB port; the
mask ROM loader enumerates as a CDC-ACM port. Then:

    tools/bl702_flash.py rom-info PORT              # read-only: secure boot, chip ID
    tools/bl702_flash.py load PORT $BL702_WORK/out/bl702_flasher_bl702.bin
    tools/bl702_flash.py backup FPORT stock/flash-512k.bin  # whole 512 KB, SHA-256 checked
    tools/bl702_flash.py write FPORT $BL702_WORK/out/dirtyjtag_bl702_flash.bin
    tools/bl702_flash.py reset FPORT

`load` prints FPORT, the port the flasher enumerates on. `write` exits
before erasing if the boot header of the image is bad. The ROM loader is in mask ROM,
so a bad flash image is recovered the same way: SW1, replug, `write` the
backup. `stock/` is git-ignored and holds the factory flash of the Dock.

The flash of the Dock is a Macronix 512 KB part (JEDEC ID 0x1320c2). The
flasher identifies it at boot with the controller timing of the ROM (clock
delay 0, clock and receive clock inverted) and sets single line mode, so
the status register is never written. `build.sh` writes the boot header
with `--flash-cfg mx25l4006e --check-all`: the flash configuration, clock
configuration and boot flags are byte-identical to the factory header, and
the ROM checks the CRCs and the SHA-256 of the image at every boot.

After the switch the FPGA tools use `openFPGALoader -c dirtyJtag` instead of
`-b tangprimer20k`, and the console is `/dev/cu.usbmodem*` instead of
`/dev/cu.usbserial-*`. Gowin Programmer and GAO drive only FTDI devices, so
they do not work with DirtyJTAG.

On the Dock, `openFPGALoader -c dirtyJtag --detect` reads idcode 0x81b and
the console carries the 57600 boot console of the stock SoC both ways. An
SRAM load of `rtl/build/primer-display.fs` (7.26 Mbit) takes 2.6 s at the
default 6 MHz request, against 3.9 s with the factory firmware; 8.5 s at
`--freq 1000000` and 1.8 s at `--freq 16000000`, where the bit loop sets
the limit.
