# MiSTer

[MiSTer](https://github.com/MiSTer-devel/Main_MiSTer/wiki) is a Terasic
DE10-Nano (Intel Cyclone V **5CSEBA6U23I7**: 41,910 ALMs, 553 M10K
blocks, a dual-core ARM HPS running Linux) with add-on boards. The SDRAM
module is required for this target. Its 16-bit SDR SDRAM has the same 13 row bits, 4
banks and 512 (or more) columns as the 32 MB on the WikiReader's own
board, so the SDRAM controller written for the OneChipBook-12 (`rtl/wikireader_sdram.sv`)
drives it unchanged.

The core is the shared fabric (`rtl/wikireader_fabric.sv`) with the full
pipelined C33 core at 60 MHz, the S1C33E07's own clock under Grifo. The
fabric's peripherals reach the MiSTer framework as follows.

| WikiReader | MiSTer |
| --- | --- |
| 32 MB SDRAM | SDRAM module, CAS latency 2 on the CPU clock |
| Boot flash (EN25F05) | Block RAM holding the MBR flash image, built in |
| microSD card in SPI mode | The image mounted in the OSD, through MiSTer's SPI-mode SD card (`sd_card.sv`) and the HPS |
| 240×208 LCD | 15 kHz video, scaled to HDMI by the framework |
| Touch panel | Mouse, keyboard or joystick (below) |
| Search, history and random buttons | F1, F2, F3 or joystick buttons 2–4 |
| Console UART (57600 baud) | MiSTer's UART (`UART_TXD`/`UART_RXD`) |

The boot path is the device's: the boot ROM model starts the MBR loader in
the flash image, which loads Grifo (`kernel.elf`) from the card, and Grifo
runs `init.app` and the applications in `init.ini`. The WikiReader is held
in reset until an image is mounted, and mounting another image restarts it.

## Files

| File | Contents |
| --- | --- |
| `system.sv` | The SDRAM system shared with the OneChipBook-12 (`rtl/wikireader_sdram_system.sv`), SD card, video and input, up to the framework's ports |
| `video.sv` | 15 kHz video timing, with guest rows read from the fabric by `rtl/wikireader_row_scanner.sv` |
| `sd_card.sv`, `make-sd-card.py` | MiSTer's SPI-mode SD card brought to the SD specification for Linux, and the script that derives it |
| `input.sv` | Keyboard, mouse and joystick events as buttons and touch-panel reports (`rtl/wikireader_ctp.sv`) |
| `lane_ram.sv` | One byte lane of the fabric's internal RAM, inferred as M10K |
| `quartus/` | The MiSTer project: `emu` (`WikiReader.sv`), project files, constraints and the PLL |
| `fetch-sys.sh` | Fetches the MiSTer framework (`Template_MiSTer`) at a pinned commit |
| `system_test.cpp`, `sim/altsyncram.sv` | Verilator boot test with SDRAM (`../board_test.h`), HPS sector service and monitor models |
| `vm/` | Lima VM and amd64 container for Quartus Prime Lite 17.0.2 under Rosetta |

### Video

A pixel lasts ten CPU clocks (6 MHz). A line is 384 pixels (15.625 kHz)
and a frame 262 lines (59.64 Hz), with the 240×208 guest image at the
start of lines 0–207 and the syncs in the borders. During the line before
each guest row, the scanner drives the fabric's scan inputs for that row
into one half of a two-row buffer. The video aspect ratio defaults to the
LCD's square dots (15:13). White on black is an OSD option.

### Input

| Input | WikiReader |
| --- | --- |
| Mouse | Moves the pointer half a dot a count; the left button touches at the pointer |
| Arrow keys | Move the pointer four dots a step |
| Enter | Touches at the pointer while held |
| A–Z, Space, Backspace | Tap that key of the reader's on-screen keyboard |
| Esc | Hides the pointer until it moves again |
| F1, F2, F3 | Search, history and random buttons |
| Joystick d-pad | Moves the pointer one dot each 16 ms |
| Joystick buttons 1–4 | Touch at the pointer, then search, history and random |

A touch at the pointer follows the pointer while it lasts, so a mouse drag
or a d-pad move with the button held drags on the touch panel. Touches
reach the guest as the touch controller's 9600-baud reports.

### SD card

`sd_card.sv` is MiSTer's SPI-mode SD card (`sys/sd_card.sv`), renamed
`wikireader_sd_card` and brought to the SD specification where Linux's SD
host driver depends on it. READ_OCR reports the 2.7–3.6 V window, each
data block ends with its CRC16 instead of two 0xFF bytes, the CSD and CID
registers go out from their most significant byte, and SEND_SCR, SD_STATUS
and SWITCH_FUNC return their data blocks (SD spec 2.00, default speed
only). The CID names the card WIKIR. Without these, Linux stops at the
voltage check, then at CSD structure version 3 and at the SCR read, and
every block would fail its CRC check. The boot loader and Grifo read the
card with or without them. `make-sd-card.py` derives `sd_card.sv` from the
framework's copy. The card appears as SDHC and requests each 512-byte
sector of the mounted image from the HPS. The fabric's fastest SPI clock
is a quarter of the CPU clock (15 MHz), within the module's limit of half
its own clock. Writes go back to the image.

### SDRAM clock

`clk_sdram`, a second PLL output at 60 MHz, drives the SDRAM's clock pin
through a DDR output register, 7.9 ns behind the CPU clock. Read data is
captured on the CPU clock's falling edge in the pins' input registers and
reaches the controller four clocks after the READ command.
`WikiReader.sdc` holds the module's timing, so TimeQuest checks both
directions of the interface.

A phase sweep in TimeQuest on the fitted design set this arrangement. The
command pins meet their checks for SDRAM clock phases of 4.0 to 13.6 ns.
Read data captured on a rising edge meets its checks from 12.8 to 19.8 ns,
or at 3.2 ns and below one clock earlier, so a rising-edge capture leaves
less than a nanosecond of phase. The falling-edge capture moves the read
data's range to 4.5 to 11.5 ns. At 7.9 ns, the worst slack on the SDRAM
pins in the four corners (slow and fast, -40 and 100 °C) is 3.4 ns. The
CPU clock's worst setup slack is 1.4 ns.

## Simulation

Building and running the board model requires Verilator, the C33
toolchain on `PATH` (for the boot ROM model) and an SD card image with
Grifo. The model holds the fabric with `sd_card.sv`, a model of the HPS's sector service (50 µs a sector
request), an SDRAM model that checks the command timing at 60 MHz, and a
monitor that checks the video timing and keeps the last frame.

```sh
make -C rtl mister-test FLASH=/path/to/flash.rom CARD=/path/to/card.img \
    MISTER_TEST_FLAGS="--until 'C33 Linux: entry'"
```

`build/mister/test --help` prints the input options: `--keys` sends key
presses, `--type` sends text to the console UART, and `--taps` sends
mouse clicks at guest dots, each starting after a console marker. A
running test saves its latest frame to the PGM path on `SIGUSR1`.

On a ZIM card from `zim/make-card-image`, the reader's search and article
open through the keyboard and mouse:

```sh
build/mister/test --run 600000000 --keys-after 'starting ZIM reader' --keys paris \
    --taps-after 'starting ZIM reader' --tap-delay-ms 3000 --taps '30,42' card.dmg zim.pgm
```

The final frame matches the reference emulator's for the same card, typed
query and tap at (30,42), apart from the 13 dots of the pointer's cross.
The Linux X11 card of the Primer's fixture runs to `XEYES PASS` with taps
1 s apart (`--tap-spacing-ms 900`), and both xeyes image hashes match the
Primer's run. With taps about 500 ms apart, xvkbd types the wrong keys.

## Quartus build

MiSTer cores are built with Quartus Prime Lite 17.0.2, an x86-64 Linux
program. `vm/` runs it on an Apple Silicon Mac in an amd64 container
under Rosetta. Put Intel's `Quartus-lite-17.0.2.602-linux.tar` in
`/tmp/mister-quartus`, then run the commands below. `setup.sh` takes the
17.0.0 base installer, the Cyclone V device file and the 17.0.2 update
out of the archive. The installers are packed executables that fail to load under
Rosetta ("bss_size overflow"), so `setup.sh` runs them under
`qemu-x86_64-static` from the VM. Quartus itself runs under Rosetta, with
two workarounds: the container preloads the system's libudev (without
it, `quartus_map` aborts in its licence host-ID lookup), and the project
uses one processor (`quartus_map`'s helper processes crash and leave it
waiting).

```sh
limactl create --name=mister-quartus rtl/boards/mister/vm/quartus.yaml
limactl start mister-quartus
rtl/boards/mister/vm/setup.sh
make -C rtl mister-rbf FLASH=/path/to/flash.rom
```

`make mister-project` assembles the project in `rtl/build/mister/quartus`
(the framework's `sys/`, the project files, `files.qip` listing the
fabric, and the `$readmemh` images). `mister-rbf` compiles it to
`output_files/WikiReader.rbf` in about 15 minutes, with the messages in
`build.log`. The design uses 13,611 of the 41,910 ALMs (32%), 150 of the
553 block RAMs (27%) and 37 of the 112 DSP blocks (33%), and meets timing
in every corner.

## On the MiSTer

Copy the RBF to the MiSTer's SD card as
`/media/fat/_Computer/WikiReader_YYYYMMDD.rbf`, and a WikiReader card
image to `/media/fat/games/WikiReader/` with a `.img` name. The image is
a whole-card copy with its MBR: a WikiReader card read with
`dd if=/dev/rdiskN of=WikiReader.img bs=4m` on a Mac, or the image that
`zim/make-card-image` writes, renamed from `.dmg` (a raw disk image
despite its name). Load the core, open the OSD (F12) and
mount the image with **Mount SD card**. The WikiReader stays in reset
until an image is mounted, then boots from it through the MBR flash and
Grifo. Writes go back to the image file.
