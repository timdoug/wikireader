# OneChipBook-12

The OneChipBook-12 is a laptop-shaped FPGA board built around an Altera
**EP1C12Q240C8N** (Cyclone, 12,060 logic elements, 52 M4K blocks of
4,608 bits, two PLLs, no multipliers). It has 32 MB of 16-bit SDR SDRAM, a
1024×768 LCD fed by VGA through an RTD2270 scaler, a keyboard with a
microcontroller, a microSD slot and an EPCS4 configuration flash. The board's SDRAM matches
the S1C33E07's memory interface. The controller adds transparent fetch
and data caches.

This directory holds the board build: the SDRAM system it shares with the
MiSTer target (`rtl/wikireader_sdram_system.sv`, the fabric of
`rtl/wikireader_fabric.sv` with the SDRAM controller of
`rtl/wikireader_sdram.sv`) and this board's boot flash, VGA output and
keyboard, its simulation, the Quartus project, and a tool that writes the
EPCS.

## Board build

| File | Contents |
| --- | --- |
| `top.sv` | Pins and PLL1: the CPU at 42.95 MHz (crystal × 2), the VGA pixel clock at 64.43 MHz (× 3) and the SDRAM clock pin at 85.91 MHz (× 4) |
| `system.sv` | The SDRAM system, VGA output and keyboard, up to the pins |
| `epcs_flash.sv` | The guest's boot flash in the EPCS4 |
| `vga_1024x768.sv` | 1024×768 VGA with the guest image at three times its size |
| `keyboard.sv` | The link to the keyboard controller: the buttons, a pointer that touches the panel, and messages for the guest |
| `lane_ram.sv` | One byte lane of the internal RAM, an explicit `altsyncram` |
| `rtl/c33_core_mc.sv` | The multi-cycle CPU core this board builds |
| `rtl/wikireader_sdram.sv` | SDRAM controller behind the fabric's fetch, data and display ports |
| `rtl/wikireader_ctp.sv`, `rtl/wikireader_row_scanner.sv` | The keyboard's touch reports and the VGA output's row scanner, shared with the MiSTer target |
| `board.tcl`, `board.sdc`, `board.sh` | Quartus project, timing constraints and build script |
| `system_test.cpp`, `../board_test.h`, `sim/cyclone_asmiblock.sv` | Verilator boot test, its shared SDRAM, card and console models, and the EPCS model |
| `tools/ocb-epcs.c` | EPCS reader and writer for a USB-Blaster on the AS header |
| `tools/ch552-blaster/` | Firmware for a CH552G USB-Blaster clone with Active Serial support |
| `keyboard-mcu/` | Firmware for the keyboard controller, with tests against `keyboard.sv` |

### SDRAM

The SDRAM clock pin runs at twice the CPU clock (`DOUBLE_RATE`), its
first edge in each CPU cycle 10 ns after the CPU clock's rising edge. A
command goes out once a CPU cycle, on that first edge: the chip select is
gated high for the second (`top.sv`). The SDRAM runs at CAS latency 2 of
its own clocks. Reads are bursts of eight beats that start at a word, and
the beats arrive two a CPU cycle, the first captured on the CPU clock's
falling edge and the second on the rising edge after it: one 32-bit word
a cycle. Writes go one column a CPU cycle. ACTIVE to READ or WRITE is
one CPU clock, PRECHARGE to ACTIVE one, and a refresh three. Each bank
keeps its last row open. With `COMPACT_SDRAM` the controller selects a
request, then checks the row and issues a READ or WRITE on a hit in the
next clock. This shares one row comparator across all ports. The controller
waits for write recovery only before PRECHARGE. Address bits 9:1 select the column, 11:10 the
bank and 24:12 the row.

The fetch port reads through a direct-mapped cache of 16-byte lines, 16 of
them on this board and 32 on MiSTer (`FETCH_LINE_BITS`). The words are in
one M4K block and the line tags in the second port of the data cache's tag
block. A request is answered in the clock after it is registered. A miss
reads its line starting at the missed word, from the clock of the miss
when the controller is idle. Each halfword answers a request for it from
the clock it arrives: the beats themselves, then those of the two clocks
before, then the block RAM, from the line in progress as soon as a read of
the block RAM returns them. The following line is then read. A line index is marked stale when a fill starts on it and
when a store lands on it, and a fill that no store to its line overlapped
clears the mark.

On OneChipBook the lower 64 words of the fetch M4K hold the 140-byte
boot program and padding. Only the upper 64 words accept cache fills.
The full 1 KiB ROM window still reads back with zeros beyond the image.
The build rejects nonzero bytes beyond the first 256. A data read of
the ROM takes the port for one clock and a simultaneous SDRAM instruction
fetch retries. Linux reached the prompt 291,263,391 clocks after Grifo
in Verilator both before and after sharing the RAM.

The data port reads through a 512-byte write-through cache of 16-byte
lines, direct mapped, with its tags and data in two M4K blocks. A read
hit's word goes to the core with `d_early` in the clock after the access
is accepted, and `d_ready` follows a clock later. A read miss reads the line,
its own word first, and is answered once it arrives. A store updates
a line it hits, is answered on the clock after it is accepted, and waits
in a one-entry buffer for its WRITE while reads that hit go ahead. The
next store waits until the last WRITE of the previous store has issued.
MiSTer keeps the two-entry buffer and parallel row checks.

The display reads a guest row's two 16-byte lines at the start of each
scan of that row into an 8×32 block RAM.

### SD card

The SPI block runs the card's clock at twice the rate its registers
select (`FAST_SCK`), so the fastest setting gives 21.5 MHz, half the CPU
clock. The SD specification allows up to 25 MHz in SPI mode. The boot flash
is on the same SPI block and keeps the selected rate, 10.7 MHz at the
fastest: `epcs_flash.sv` needs SCK low for two clocks to change the address
bits before the EPCS samples them.

SD DMA shares an address incrementer between RX stores and TX sends.
The IDMA source register holds the payload after the load. A second
register holds either the received word or the decremented IDMA count
until memory accepts the write. The fabric selects the bus directly
from the DMA request and blocks new transfers through its reply cycle.

### CPU core and internal RAM

The board builds `rtl/c33_core_mc.sv`, a multi-cycle C33 core, in place of
the pipelined `c33_core.sv`. It executes one instruction at a time, in one
or more steps. A fetch unit keeps up to three halfwords queued ahead,
decode reads only the queue's head register, and an instruction that
continues in sequence enters execute on the last step of the one before,
decoded into registers. Direct branch targets are added during decode, so
a taken branch requests its target in its own execute step, and a taken
delayed branch switches the fetch stream to its target while the delay
slot executes. The core has a branch target buffer of `TB_N` entries,
0 in this build to fit. Each entry keeps the first halfword fetched after
a switch to a word-aligned direct branch target. A later switch to the
same address puts it in the queue and requests the following halfword at
once, so the target executes a clock sooner. A store to an entry's word
empties the entry, and an exception or any switch other than a direct
branch empties them all. The register file is two 16×32 M4K blocks with a
write bypass.

A load or store addressed by its base register alone, or by SP and an
offset added during decode, is requested in its execute step. Any other
access has its address formed there and is requested in the step after. A load
retires when it issues, and the instructions behind it execute while it is
in flight unless they name its register. The data waits in a one-entry
pending write until a step leaves the register file's write port free. A
read hit's data enters the pending write with `d_early`, a clock before
the access completes, so an instruction that names the register waits one
clock. The fabric passes `d_early` only for the core's own accesses; the
Primer's controllers tie it low and the pipelined core leaves it unused.

The barrel shifter does any shift or rotate in one execute step. It checks
the zero flag after the coarse shift, in parallel with the remaining shift
of up to seven bits. JPR reads the displacement on register port B so the
adder chooses between that port and an immediate. Direct jumps and calls
use the target from decode. The radix-4 Booth multiplier processes two
bits a clock with one adder, taking 16 steps plus one for unsigned
correction.

The core's tests run against it with
`make test test-compiled test-random C33_TEST_CORE=c33_core_mc.sv`.

The fabric's `LANE_RAM` option builds the 22 KB internal RAM from four
byte-lane modules. This board's `lane_ram.sv` makes each 5,632-byte lane
three explicit `altsyncram` parts in eleven M4K blocks: 4,096 bytes as
eight 4096×1 blocks, 1,024 as two 1024×4 blocks and 512 as one 512×8
block. Each port's output then passes a three-way multiplexer. With
eleven 512×8 blocks in depth the multiplexer is eleven-way, about 120
logic elements a lane. Quartus 11 ran for over ten minutes without finishing on the same
RAM written as an array.

The fabric's `SHARED_REG_RAM` option reads the LCD, GPIO, interrupt,
clock and SDRAM registers back from one 128×32 M4K block. Its read
address is registered from each request as it is accepted, and a write
merges its byte lanes into the word read.

Internal RAM, the registers above, boot ROM and chip ID reads share one
byte aligner. RAM returns a word one cycle after the request. I/O takes
two cycles, so the fabric saves the byte offset alongside the I/O word.
DMA registers inside the interrupt range already return the requested
byte in the low bits and use an offset of zero. External SDRAM aligns
its own reads and bypasses the aligner.

On writes the fabric saves the internal RAM's shifted word for the LCD,
GPIO and interrupt registers. It also keeps the original data for
peripherals such as DMA that take a byte in the low bits.

All six 16-bit timers are present. Each prescaler checks just the low
bits needed for the selected divisor and lets those bits wrap naturally.
The timers share two selectors for the high ten and low six bits of a
DAC write. Linux programs timer 3 to wake from suspend on IRQ 42.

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

Linux can also scan out all 1024×768 pixels from a 96 KiB monochrome
framebuffer. The console then shows 85×48 characters. Run `startx`
for the full desktop or `WR_X11_CLASSIC=1 startx` for the scaled desktop.
Grifo and the original firmware keep the scaled display.

The FPGA register at `0x00301afc` reads as `0x57520400` on this board
and the Primer HDMI build. Earlier 800×600 Primer images report
`0x57520320`. Write a 128-byte aligned
physical SDRAM address ORed with `0x55` as a word to select the full
output. Reset, a zero write, or a normal LCDC MADD write selects the
scaled panel. The output switches during vertical blanking. Each row
is 128 bytes, bit 7 first, with set bits black. The scanner fetches
four 32-byte blocks through the display port while showing the previous
row. Both modes share the same two-row block RAM. The falling-edge
SDRAM buffer read feeds a halfword register on the next rising edge.
Byte selection and the row RAM write then have a full CPU clock. This
delays both modes' row writes by one clock and keeps the same request
rate and pixel timing. The FPGA pointer
overlay belongs to the scaled panel. X draws its own cursor.

`make -C rtl native-video-test` at the repository root checks every
active pixel of both full-screen outputs with delayed memory responses.

### Keyboard

The keyboard controller (`keyboard-mcu/`) and `keyboard.sv` exchange messages
over two wires. This build needs version 2 of the firmware in the
controller. An external PS/2 keyboard can't be used: the socket is on the same
two wires. This build doesn't take input from a physical touchpad.

| Key | WikiReader input |
| --- | --- |
| F1, F2, F3 | Search, history and random buttons |
| F4 | Show or hide a pointer over the guest image |
| Arrow keys, while the pointer shows | Move the pointer, four dots at a press and eight at each repeat |
| Enter, while the pointer shows | A touch at the pointer while Enter is held; arrow keys drag it |
| Esc, while the pointer shows | Hide the pointer |
| Every other key, and the arrow keys, Enter and Esc while the pointer is hidden | A key message with a USB HID usage |

`keyboard-mcu/README.md` has the keys with Fn.

Touches reach the guest as the 9600-baud reports of the touch controller.
An arrow key, Enter or Esc stays with the side that took the press until
the release, so the guest receives presses and releases in pairs.

The guest receives the position of the pointer only while Enter is held.
On the 1024×768 X desktop the pointer is invisible and the arrow keys
alone do not move the X cursor. Hold Enter with the arrow keys to drag
it, or tap Enter to click at the current position.

The message port is at `0x301E00`:

| Register | Contents |
| --- | --- |
| `0x301E00`, read | Bit 31 set with a message, bits 21:16 the type, bits 15:8 data byte 1, bits 7:0 data byte 0; the read removes the message |
| `0x301E00`, write | A message for the controller in the same layout; ignored while the last one waits |
| `0x301E04` | Bit 0 enables the interrupt for a received message, bit 1 for a free send slot; bits 8 and 9 read the two conditions |

The interrupt is port input 0, vector 16. The flag is set when the first
enabled condition becomes true, and a handler clears the flag and then works
until neither is true. `keyboard-mcu/README.md` lists the messages.

The port A straps read 6 on this board, which firmware decodes as board
revision 14 (`BOARD_REVISION_ONECHIPBOOK12` in
`samo-lib/include/boards/samo_a1.h`). The card image is the WikiReader
card image: each system below tests the revision at start and takes the
keyboard path on revision 14 only.

| Software | With the keyboard |
| --- | --- |
| Grifo | `EVENT_KEY_DOWN` and `EVENT_KEY_UP` with a USB HID usage and the modifiers, `EVENT_KEY` with the typed character, and `keyboard_present()` |
| Launcher (`init.app`) | The arrow keys move the selection and Enter starts the application |
| `zim.app`, `wiki.app` | Search with nine results in place of the on-screen keyboard; Up and Down move a cursor over the results and the links of an article, Enter opens, PgUp, PgDn and Space page, Esc goes back, F5 shows the wiki selection |
| Linux console | `onechipbook12-ec` feeds the 85×48 terminal, or 40×26 with older display support. `wr-keyboard` stays hidden |
| Linux | The battery in `/sys/class/power_supply/battery`, the keyboard backlight in `/sys/class/leds`, the USB-C serial port `ttyOCB`, and `video_output` and `display_text` in `/sys/bus/platform/drivers/onechipbook12-ec/301e00.embedded-controller` |
| X | Xorg uses the keyboard and opens a 128×52 xterm at full resolution or 32×22 in classic mode |
| NuttX | `/dev/kbd0` through the keyboard upper half; the terminal uses the whole panel, 23 rows |

The other Grifo applications read the buttons and the touches of the
pointer.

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
display through a VGA monitor. The SDRAM model runs at the SDRAM clock
and checks the command timing at CAS latency 2 (tRCD, tRP and tWR of two
clocks, tRAS of 42 ns and tRC of 60 ns, the refresh interval and bus
turnaround), and the monitor checks every frame's 3×3
dots and black border. The test passes at Grifo's entry; with
`OCB_TEST_FLAGS="--until TEXT"` it runs on until the console shows TEXT,
and `--run CLOCKS` runs that many clocks past the entry.
The firmware of the keyboard controller runs in a model of the chip, so sdcc is
needed. `--keys KEYS` presses keys of the matrix once the console has
shown the text of the `--keys-after TEXT` before it, or at the entry of Grifo
without one; the pair repeats. KEYS holds characters and names in braces
such as `{right}`, `{enter}` and `{f4}`, and an uppercase letter is typed
with Shift held. It writes the last
frame's guest image to `build/onechipbook12/guest.pgm` and the whole screen
to `screen.pgm`. Past Grifo's entry it prints the core's clocks by state
(load holds split by cause, 21 a sleep), fetch stream switches per 100
words by kind, fetch waits by the SDRAM controller's state, its memory
steps by region and the data cache's read hits and misses. With
`OCB_LINE_CLOCKS` set in the environment, each console line is followed by
the clocks since Grifo's entry and the SD blocks read so far. Grifo's
timers count in 60 MHz units; multiply by 60/42.95 for the board's time.

The table compares the board model at 42.95 MHz with wremu's model of
the original device using the same card images. The first trial kept
the two-store controller and nine-clock multiplier. The second used the
compact controller and 17-clock multiplier and bypassed the data cache.
Both trials used the previous four-timer configuration.

| Workload | Two stores | Cache bypass | Six timers, compact | wremu |
| --- | ---: | ---: | ---: | ---: |
| zim.app, Wikivoyage 2026-06 Paris, `screen_us` | 2.37 s | 3.33 s | 2.54 s | 3.42 s |
| Linux, uptime at `C33 console: prompt up` | 3.91 s | 4.99 s | 4.20 s | 5.10 s |

Both board timings include the 60/42.95 correction. The six-timer
simulation reached the prompt 257,222,738 clocks (5.99 s) after Grifo's
entry, including loading Linux from SD. Typing `stty size` on the
model returned `26 40` with the classic console. These comparisons cover these two workloads in
simulation. Multiply-heavy loops in particular can take longer.

After building the Linux image and `linux/x11/build.sh` test clients,
run `python3 linux/x11/run.py --onechipbook` from the repository root
to boot the RTL model, check `stty size` for `48 85`, start Xorg and
check the 1024×768 desktop. This takes much longer than the pixel test.
The log and last full frame are under `linux/artifacts/x11-onechipbook/`.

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
them. The bytes of the `.rpd` are bit-reversed on the way, because the file
holds them least significant bit first. `write FILE OFFSET` writes any
sector-aligned range in plain EPCS byte order, which also restores a file
made by `read`. Every command
first reads the EPCS silicon ID and stops unless it reads 0x12 (EPCS4).
The tool holds nCONFIG low while it runs, and reads the EPCS in byte shift
mode with the requests queued. A full read takes 8 seconds with the CH552G
cable. The cable has to stop accepting requests while its reply buffer is
full; the tool stops with an error if replies are lost.
Sectors that already hold the new data are kept, and blank sectors are not
erased. Every byte in the range is compared with the EPCS, before the
writes for kept sectors and after them for written ones. A new bitstream
takes about 14 seconds.
Every exit, including errors and Ctrl-C, releases nCONFIG.
`tools/ch552-blaster/` has working firmware for the cheap CH552G clones.

## Battery

The FPGA has no connection to the battery: the EP1C12 has no A/D converter. The
keyboard controller measures the voltage through a 10k/30k divider (`VBATADC`)
and reads the charge LED of the IP2312 charger (`CHGLED`). Linux gets both in
messages. The power switch is mechanical, so software can't cut the power.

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
| Keyboard controller clock, data; also the PS/2 socket | 68, 67 |
| Reset (active low) | 153 |
| LEDs 1–9 | 43–50, 240 |
| DIP switches 1–8 | 53–60 |
| DB9 #1 pins 1–7 | 1–7 |
| DB9 #2 pins 1–7 | 8, 11–16 |
| USB host D+, D− | 239, 238 |

The keyboard MCU drives the clock of the link and pulls reset low on FN+R. The
watchdog (`wikireader_watchdog.sv`) starts the same reset: Grifo uses it for a
reboot, and Grifo and Linux keep it running to restart a system that hangs. The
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

For fast iteration, run `make -C rtl onechipbook12-smoke` from the repo
root. It exercises SPI, DMA, timers, interrupt priority, boot ROM
collisions and back-to-back RAM and I/O reads in Icarus. Set `FLASH`
to an absolute path if the MBR image is elsewhere.
Use the following commands from this directory for a batch of changes.

| Command | What it checks | Output under `/private/tmp/q11/work/` |
| --- | --- | --- |
| `./board.sh map` | Mapped LUTs and register counts, without fitting | `board-map/` |
| `./board.sh quick` | Fast Fit and TimeQuest at the board clocks, skipping assembly | `board-quick/` |
| `./board.sh` | High-effort placement, routing, timing and EPCS image | `board/onechipbook12.rpd` |

The script replaces its output directory at the start of a build.
Both shorter runs keep the last programming image intact. Fast Fit gives
an early timing estimate. Check the full build's slack before programming
with `tools/ocb-epcs`. A seed sweep is useful if timing is marginal.

### Synthesis comparisons

Quartus counts register-only cells separately before packing. The map
script adds the top-level LUT-only and LUT/register columns. This sum
matched the fitted LE count in six previous Minimize Area builds. The
fitter can still need extra LEs for registers. Only a fit checks routing
and timing.

| Cumulative change | Mapped LUTs | Registers |
| --- | ---: | ---: |
| Cyclone Area baseline (`a45daeef`) | 10,937 | 4,111 |
| Share SD DMA registers and incrementer | 10,801 | 4,079 |
| Simplify arbitration and timer reads | 10,764 | 4,079 |
| Share fetch RAM with boot ROM (`d134663c`) | 10,675 | 4,049 |

### Fitted baseline at `a45daeef`

The EP1C12Q240C8 build supports both scaled and full-screen scanout.
Fast Fit of the 11,333 LE build missed CPU setup by 7.817 ns. The
standard fit below meets the board clocks.

| Quartus II 11.0, standard fit, placement effort ×4, maximum router timing optimization | Result |
| --- | --- |
| Logic elements | 10,937 of 12,060 (91%), 1,123 free |
| M4K blocks | 52 of 52 |
| Pins | 86 of 173 |
| CPU clock | 42.95 MHz, setup slack 1.398 ns, Fmax 45.80 MHz |
| Pixel clock | 64.43 MHz, setup slack 3.352 ns |
| SDRAM outputs | setup 4.566 ns, hold 2.007 ns slow model, 0.750 ns fast |
| SDRAM reads | setup 2.504 ns slow model, hold 1.481 ns fast |
| Worst hold slack | 0.339 ns fast model |

The default uses seed 1, `CYCLONE_OPTIMIZATION_TECHNIQUE AREA` and
`AUTO_PACKED_REGISTERS_CYCLONE MINIMIZE_AREA`. Quartus 11 leaves this
device on Balanced with the generic `OPTIMIZATION_TECHNIQUE AREA`.
Before full-screen scanout, packing registers into occupied logic elements
saved 351 LEs and reduced setup margin by 1.213 ns. All runs keep the same clock
constraints. The CPU Fmax is a timing estimate, and the board still
runs at 42.95 MHz. The previous critical path ran from register file bank A
through the barrel shifter to the zero flag. The tightest CPU-clock path
now runs from the display buffer to the VGA row RAM in half a clock.
The tightest full-cycle path goes from DMA arbitration to an internal RAM
write enable (1.446 ns slack).

| Seed 1 comparison | Fitted LEs | Free LEs | CPU setup slack |
| --- | ---: | ---: | ---: |
| Previous board build, four timers | 11,770 | 290 | 0.727 ns |
| CPU alignment and flag logic, LCD and timer decode | 11,621 | 439 | 2.097 ns |
| Add compact SDRAM and 17-clock multiply | 11,095 | 965 | 1.943 ns |
| Restore timers 3 and 4 | 11,568 | 492 | 1.741 ns |
| Add Minimize Area register packing | 11,217 | 843 | 0.528 ns |
| Add 1024×768 scanout alongside the scaled display | 11,333 | 727 | 1.087 ns |
| Keep the selected SPI rate for the boot flash | 11,340 | 720 | 1.363 ns |
| Replace the PS/2 ports with the keyboard link | 11,134 | 926 | 0.879 ns |
| Add the watchdog | 11,335 | 725 | 0.805 ns |
| Simplify CPU, I/O alignment and timers, Balanced | 10,963 | 1,097 | 1.050 ns |
| Switch synthesis to Cyclone Area | 10,937 | 1,123 | 1.398 ns |
| Same changes with automatic resource sharing and mux restructuring forced on | 10,966 | 1,094 | 0.771 ns |

If an edit needs more setup margin, remove the packing assignment to
use Auto. With all six timers, Auto gave 1.741, 1.176 and 1.493 ns of
CPU setup slack for seeds 1, 2 and 3 before full-screen scanout.
The 10,937 LE build uses 1,198 of 1,206 logic array blocks, up
from 1,194. Average interconnect usage remains 66%. Most free elements
are in partly occupied blocks, so check placement after adding a feature.

Quartus warns that the PLL rounds the requested 10 ns SDRAM phase
shift to 9.943 ns. TimeQuest derives the clock from the fitted PLL.
The fast-model and SDRAM read figures come from
`create_timing_netlist -model fast` and `report_timing` on the 10,937 LE build.
The SDRAM limits in `board.sdc` assume a PC133-class part and 1 ns of
trace delay. The board's exact SDRAM part is unconfirmed.
As in the previous fit, TimeQuest reports five unconstrained inputs and
29 unconstrained outputs. The reported margins cover the constrained
paths only.

Fitted logic elements by entity, after register packing. The indented
peripheral rows are included in the peripheral total.

| Entity | Logic elements |
| --- | ---: |
| Whole design | 10,937 |
| CPU core (`c33_core_mc.sv`) | 3,299 |
| Peripherals (`wikireader_boot_io`) | 3,884 |
| – 16-bit timers (six channels) | 1,406 |
| – SD DMA | 832 |
| – SPI | 337 |
| – consoles | 323 |
| – interrupt controller | 296 |
| – GPIO | 144 |
| Fabric glue, boot ROM and shared register RAM | 1,475 |
| Internal RAM read multiplexers | 129 |
| SDRAM controller | 1,177 |
| LCD controller | 419 |
| Keyboard link and touch sender | 258 |
| VGA | 295 |
| Top level | 1 |

The M4K blocks hold the internal RAM (44), the register file (2), the
shared register RAM, the SDRAM controller's fetch cache, data cache tags,
data cache and display buffer, and the VGA row buffer. Cyclone I has no
LUT RAM, so every register array either fills a whole M4K block or becomes
flip-flops, and Quartus builds RAMs of eight words from logic. This baseline built the boot ROM from logic.
Sharing it with the fetch cache keeps both M4K register file banks.

### Trading compatibility or speed for space

Two exploratory Fast Fits used Balanced synthesis, seed 1 and Minimize
Area packing. Neither trial changes the default build. Fast Fit and the
standard fit can give different timing margins.

| Experiment | Fitted LEs | Free LEs | CPU setup slack |
| --- | ---: | ---: | ---: |
| Timers 0, 2, 3 and 5 with immediate compare writes, full CPU and DMA | 10,254 | 1,806 | 0.786 ns |
| Six timers with immediate compare writes, simpler CPU memory path, omit IDMA | 10,169 | 1,891 | 1.336 ns |

The first trial keeps both caches and all CPU fast paths. Linux uses
timers 0 and 5 for the clocksource, 2 for clock events and 3 to wake
from suspend. The trial sets `TIMER_CHANNELS` to `6'b101101` and bypasses
the compare buffers even when control bit 5 requests them. The stock
contrast driver accesses timer 1, and firmware expecting a buffered
compare update can see a new value too soon.

With the same Linux card image in Verilator, the prompt appeared 291.3
million clocks after Grifo's entry with the full design and 290.7 million
with the first trial. With just the CPU changes from the second trial
and full peripherals it took 304.3 million clocks. Those changes request
all memory accesses after address calculation and stall for a load's
writeback instead of forwarding it. The second trial combined those
changes with reduced peripherals to measure area only. Grifo uses IDMA
for byte transfers, so removing it would also require a firmware audit.
Neither trial frees an M4K block.
