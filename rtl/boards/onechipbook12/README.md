# OneChipBook-12

The OneChipBook-12 is a laptop-shaped FPGA board built around an Altera
**EP1C12Q240C8N** (Cyclone, 12,060 logic elements, 52 M4K blocks of
4,608 bits, two PLLs, no multipliers). It has 32 MB of 16-bit SDR SDRAM, a
1024×768 LCD fed by VGA through an RTD2270 scaler, a PS/2 keyboard, a
microSD slot and an EPCS4 configuration flash. The board's SDRAM matches
the S1C33E07's memory interface, so this target is the original machine
without a cache.

This directory holds the board build: the shared fabric from
`../tang_primer_20k/top.sv` with this board's SDRAM controller, boot flash,
VGA output and keyboard, its simulation, the Quartus project, and a tool
that writes the EPCS.

## Board build

| File | Contents |
| --- | --- |
| `top.sv` | Pins and PLL1: the CPU and the SDRAM clock pin at 42.95 MHz (crystal × 2), the VGA pixel clock at 64.43 MHz (× 3) |
| `system.sv` | The fabric, SDRAM controller, VGA output and keyboard, up to the pins |
| `sdram.sv` | SDRAM controller behind the fabric's fetch, data and display ports |
| `epcs_flash.sv` | The guest's boot flash in the EPCS4 |
| `vga_1024x768.sv` | 1024×768 VGA with the guest image at three times its size |
| `keyboard.sv` | PS/2 keyboard as the WikiReader's buttons and touch panel |
| `lane_ram.sv` | One byte lane of the internal RAM, an explicit `altsyncram` |
| `board.tcl`, `board.sdc`, `board.sh` | Quartus project, timing constraints and build script |
| `system_test.cpp`, `sim/cyclone_asmiblock.sv` | Verilator boot test and EPCS model |
| `keyboard_test.sv` | Keyboard testbench |
| `tools/ocb-epcs.c` | EPCS reader and writer for a USB-Blaster on the AS header |

### SDRAM

The SDRAM runs on the CPU clock at CAS latency 2. Reads are bursts of
eight, cut short with BURST TERMINATE for the data port's one- and
two-beat reads, and writes go one column at a time. Each bank keeps its
last row open. Address bits 9:1 select the column, 11:10 the bank and 24:12
the row.

The fetch port reads through two 16-byte line buffers. A miss fills its
line, and the following line is then read into the other buffer. The data
port carries one access at a time. A store is answered on the clock after
it is accepted, and the port stays busy until the store reaches the SDRAM.
The display reads a guest row's two 16-byte lines at the start of each
scan of that row into an 8×32 block RAM.

### Internal RAM and multiplier

The fabric's `LANE_RAM` option builds the 22 KB internal RAM from four
byte-lane modules, and this board's `lane_ram.sv` makes each lane an
explicit `altsyncram` of eleven 512×8 M4K blocks. Quartus 11 maps the
explicit RAM in under a minute. It ran for over ten minutes without
finishing on the same RAM written as an array.

The core's `ITERATIVE_MULTIPLY` option replaces the 33×33 multiplier array
with a 33×9 array that takes eight multiplier bits a clock: mlt.w takes six
clocks and mlt.h four, against seven and five on the S1C33E07.

### Boot flash

The guest's 64 KB EN25F05 image sits at offset 0x70000 of the EPCS4, above
the bitstream. `epcs_flash.sv` passes the guest's READ (03) and FAST READ
(0B) to the EPCS through the `cyclone_asmiblock` primitive and forces the
address's bits 18:16 to one. READ STATUS (05) and READ ID (9F) are answered
in the FPGA with the EN25F05's values. The EPCS's chip select rises before
the eighth bit of every other command, so a guest's erase or program
command never reaches the EPCS.

### Display

The VGA output uses the VESA 1024×768 timing at 64.43 MHz (59.5 Hz). The
240×208 guest image fills 720×624 pixels in the middle of the screen, each
dot drawn as three by three pixels, on a black border. While a guest row is
on screen, the pixel side asks the CPU side for the next row. The CPU side
then walks the row through the fabric's scan inputs at two clocks a dot and
stores each dot in a two-row buffer, a dual-clock block RAM.

### Keyboard

| Key | WikiReader input |
| --- | --- |
| F1, F2, F3 | Search, history and random buttons |
| A–Z, Space, Backspace | A tap on that key of the reader's on-screen keyboard |
| Arrow keys | Move a pointer over the guest image, four dots a step |
| Enter | A touch at the pointer while Enter is held; arrow keys drag it |
| Esc | Hide the pointer until the next arrow key |

Touches reach the guest as the touch controller's 9600-baud reports. The
on-screen key positions are the reader keyboard's (`wiki.app`, `zim.app`),
also in `emulator/src/touch.c`.

### Console

The guest console is on DB9 #1: pin 2 receives and pin 3 transmits, at
3.3 V LVTTL.

### Simulation

```sh
make -C rtl onechipbook12-test FLASH=samo-lib/mbr/flash.rom CARD=/path/to/card.img
make -C rtl onechipbook12-keyboard-test
```

`onechipbook12-test` boots the board system in Verilator: the MBR flash
from the EPCS model, Grifo from the card into the SDRAM model, and the
display through a VGA monitor. The SDRAM model checks the command timing
at CAS latency 2 (tRCD, tRP, tRAS and tWR of two clocks, the refresh
interval and bus turnaround), and the monitor checks every frame's 3×3
dots and black border. The test passes at Grifo's entry; with
`OCB_TEST_FLAGS="--until TEXT"` it runs on until the console shows TEXT,
and `--run CLOCKS` runs that many clocks past the entry. It writes the last
frame's guest image to `build/onechipbook12/guest.pgm` and the whole screen
to `screen.pgm`.

### Programming the EPCS

`tools/ocb-epcs.c` drives a USB-Blaster (USB ID 09fb:6001, clones
included) on the board's active serial header through libftdi:

```sh
cc -O2 -o ocb-epcs rtl/boards/onechipbook12/tools/ocb-epcs.c $(pkg-config --cflags --libs libftdi1)
./ocb-epcs read stock-epcs.bin      # keep the board's original contents
./ocb-epcs program /private/tmp/q11/work/board/onechipbook12.rpd samo-lib/mbr/flash.rom
```

`program` writes the bitstream at offset 0 and the boot flash image at
0x70000, verifies both, and releases nCONFIG so the FPGA configures from
them. `write FILE OFFSET` writes any sector-aligned range. Every command
first reads the EPCS silicon ID and stops unless it reads 0x12 (EPCS4).
The tool holds nCONFIG low while it runs. The answer bit used for DATAOUT
(bit 1) comes from the USB-Blaster's documented AS-mode protocol and is
unverified on this board.

## Board

The pin numbers come from the OneChipBook-12 Technical Reference (Rev 1.01)
and its schematic page (OneChipBook Rev0.3).

| Function | FPGA pins |
| --- | --- |
| 21.47727 MHz crystal | CLK0 28, also CLK1 29 |
| SDRAM D0–D7 | 181–188 |
| SDRAM D8–D15 | 222, 219, 218, 217, 216, 215, 214, 213 |
| SDRAM A0–A12 | 203, 206, 207, 208, 235, 234, 233, 228, 227, 226, 202, 225, 224 |
| SDRAM BA0, BA1 | 200, 201 |
| SDRAM RAS#, CAS#, WE#, CS# | 196, 195, 194, 197 |
| SDRAM LDQM, UDQM | 193, 223 |
| SDRAM CLK, CKE | 38 (PLL1 output), 39 |
| microSD DAT0–DAT3, CLK, CMD | 62, 61, 66, 65, 63, 64 |
| VGA HSYNC, VSYNC | 75, 74 |
| VGA red 5–0 | 104, 101, 100, 99, 98, 95 |
| VGA green 5–0 | 94, 93, 88, 87, 86, 85 |
| VGA blue 5–0 | 84, 83, 82, 79, 78, 77 |
| PS/2 clock, data | 68, 67 |
| Reset (active low) | 153 |
| LEDs 1–9 | 43–50, 240 |
| DIP switches 1–8 | 53–60 |
| DB9 #1 pins 1–7 | 1–7 |
| DB9 #2 pins 1–7 | 8, 11–16 |
| USB host D+, D− | 239, 238 |

The keyboard MCU drives the PS/2 lines and pulls reset low on FN+R. The
board's CH340C connects to that MCU, not to the FPGA. The DB9 pins are
3.3 V LVTTL through 100 Ω, and a serial console on them requires a
3.3 V adapter. A 6-bit resistor DAC per colour drives the VGA output, and the
built-in LCD shows that signal through its scaler.

The FPGA configures from the EPCS4 in Active Serial mode. The front-panel
programming port is the only way in: TDO is unconnected, so a bitstream
can't be loaded over JTAG, and the EPCS is rewritten for every test.

## Quartus II 11.0

Quartus II 11.0sp1 Web Edition is the last free release with Cyclone I
devices. Later Web Editions exclude the family, and the paid Subscription
Edition includes it through 13.0sp1. The Web Edition runs without a licence
file. [Device support by release](https://www.altera.com/design/guidance/software/device-support)

`quartus/setup-vm.sh` installs the base 11.0 release (build 157) from
Altera's `11.0_quartus_free_linux.sh` into a Lima VM named `quartus11`:

```sh
rtl/boards/onechipbook12/quartus/setup-vm.sh /path/to/11.0_quartus_free_linux.sh
```

The script runs on an Apple silicon Mac. It works as follows:

- The VM is Debian arm64. Quartus 11.0 ships only 32-bit x86 Linux
  binaries, and Rosetta translates only 64-bit code, so the tools run
  through qemu-i386 user emulation.
- The installer GUI isn't used. The Linux binaries, common files,
  device database and Cyclone device archive are extracted from the
  makeself file. `quartus/qda.py` unpacks the `.qda` device archive.
- `quartus/q11 TOOL ARGS` runs a tool inside the VM. Quartus's own
  `adm/qenv.sh` greps `/proc/cpuinfo` for `sse` and exits on an arm64
  host, so `q11` sets the same environment itself.
- The Quartus tree sits on an ext4 image formatted without hashed
  directory indexes (`/var/lib/altera.img`, mounted at `/opt/altera`).
  Under qemu-user, a hashed ext4 directory lists as empty to 32-bit
  programs, because the 64-bit hash offsets don't fit the 32-bit `getdents` call.
  Tcl then fails to load tcllib, and the timing analyzer stops.

The VM mounts `/private/tmp/q11` writable and the repository read-only.
Project outputs go under `/private/tmp/q11/work`.

## Core fit

`core-fit.sh` fits `c33_core` alone into the EP1C12Q240C8 and prints the
logic element count and fmax. `core_fit.v` feeds every core input from a
shift chain and folds every output except the retirement trace into one
pin, so each core path is timed from register to register.

| Quartus II 11.0, standard fit, one placement | Result |
| --- | --- |
| Logic elements | 7,004 of 12,060 (58%) |
| fmax | 43.98 MHz |
| Setup slack at 60 MHz | −6.071 ns |

The single-cycle 33×33 multiplier is still in that count. The slowest
paths run from the fetch queue's instruction bits through decode into the
fetch address (`q_pc`, `q_insn`, `ag_offset`). Under emulation on an M-series Mac,
the whole compile takes about 11 minutes: synthesis 2.5, the fitter 8.5.

The first board build runs the CPU at 42.95 MHz, twice the crystal.

## Board synthesis

`board.sh` runs the whole flow and ends with `onechipbook12.rpd`, the
image `tools/ocb-epcs` writes. `board.sh map` stops after synthesis, about
nine minutes under emulation, and prints the logic element and memory
totals. Outputs go to `/private/tmp/q11/work/board`.

The board system doesn't fit the EP1C12 yet. Synthesis with the explicit
internal RAM and the single-cycle multiplier:

| Entity | Logic elements |
| --- | --- |
| Whole design | 17,812 of 12,060 |
| CPU core | 7,907 |
| – register file (two banks of 16×32 flip-flops) | 2,412 |
| – multiplier | 1,310 |
| Peripherals (`wikireader_boot_io`) | 6,329 |
| – 16-bit timers (six channels) | 1,647 |
| – interrupt controller | 1,260 |
| – SD DMA | 1,134 |
| – register storage (`wikireader_reg_ram`, three instances) | 1,647 |
| – SPI, consoles, GPIO | 1,219 |
| Fabric glue | 1,316 |
| SDRAM controller | 956 |
| LCD controller | 646 |
| Keyboard and VGA | 623 |

With `ITERATIVE_MULTIPLY` the multiplier takes 355 logic elements and the
whole design 17,050.

That synthesis also used 57 M4K blocks, against the device's 52: 44 for
the internal RAM, and one each for every byte lane of the GPIO and LCD
register RAMs, which hold 32 and 64 bytes. Cyclone I has no LUT RAM, so
every register array either fills a whole M4K block or becomes flip-flops.
