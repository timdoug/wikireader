# Tang Primer 20K Dock

Use the **Sipeed Tang Primer 20K with the Dock** and the **JST-4300QWA-V01
4.3-inch 480×272 parallel RGB panel** specified in Sipeed's Dock example.
The Dock has a 40-pin display connector and microSD slot. The 20K module
has 128 MiB of DDR3. The stock firmware reported
about 13.3 MiB allocated by the time it opened the keyboard, so the Tang
Nano 20K's built-in 8 MiB would leave it short. [Primer 20K
documentation](https://wiki.sipeed.com/hardware/en/tang/tang-primer-20k/primer-20k.html),
[Dock display setup](https://wiki.sipeed.com/hardware/en/tang/tang-primer-20k/start.html),
[Nano 20K memory](https://wiki.sipeed.com/hardware/en/tang/tang-nano-20k/nano-20k.html).

The display connects to Dock J7, a 40-pin, 0.5 mm pitch FPC connector with
3.3 V logic and a backlight driver set to about 19 mA. The reference panel
lists 21 V at 20 mA for the backlight. The FPGA uses a 9 MHz pixel clock
in the 27 MHz builds and 10 MHz in the 60 MHz DDR3 build, with 525 clocks
per line and 286 lines per frame. The panel measures the back porches from
the falling sync edges, giving 43 clocks and 12 lines.
For a substitute panel, check the pinout, flex contact orientation,
backlight rating, and timing against these specs.
[JST-4300QWA-V01 datasheet](https://dl.sipeed.com/TANG/Nano%209K/6_Chip_Manual/EN/LCD_Datasheet/4.3inch_LCD_Datashet%28RGB%29.pdf),
[Sipeed RGB examples](https://github.com/sipeed/TangPrimer-20K-example#rgb_lcd),
[Dock schematic](https://dl.sipeed.com/TANG/Primer_20K/02_Schematic/).

## Program the display test

Install Yosys, nextpnr-himbaechel with the Gowin database, Apicula
(`gowin_pack`), openFPGALoader, and the repo's C33 cross toolchain.
The [OSS CAD Suite](https://github.com/YosysHQ/oss-cad-suite-build) bundles
the FPGA tools for macOS and Linux. With its `bin` on the PATH, run from the
repository root.

```sh
make -C rtl primer-display \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

Connect the matching RGB panel with power off. Connect the Dock's USB JTAG
port and load the bitstream into FPGA SRAM. Earlier Dock revisions have a
core-enable DIP switch. [Sipeed's Dock setup
notes](https://wiki.sipeed.com/hardware/en/tang/tang-primer-20k/start.html).

```sh
openFPGALoader -b tangprimer20k -m rtl/build/primer-display.fs
```

The C33 display test draws a monochrome pattern and a picture-in-picture
overlay, then halts. The 240×208 guest image is centered at 1× on the RGB
panel. The first user LED signals HALT and the second signals a CPU fault.
`make -C rtl primer-display-test` checks the pixel clock, sync, blanking,
and all 130,560 active RGB pixels in simulation. The routed display build
runs the CPU from the 27 MHz board clock, and nextpnr estimates a maximum of
65.65 MHz. Hardware programming and the physical panel have yet to be tested.
The [vendor examples and pinout](https://github.com/sipeed/TangPrimer-20K-example)
document the display and DDR3 connections.

## Run the stock loader

Supply a 64 KiB WikiReader boot flash dump and an image of the original
microSD card. The build embeds a read-only copy of the flash in block RAM.
It stores up to 128 distinct non-erased 256-byte pages. The replacement
reset ROM reads the first boot sector from SPI flash offset 1 and jumps to
the original code. The packer groups the payload into 2 KiB banks. The low
address bits read one row across the banks, and the registered high bits select
the byte for the SPI response. To check a dump, run
`make -C rtl primer-flash-test FLASH=/path/to/flash.rom`. The test reads all
64 KiB over SPI and checks the wrap back to address zero.

```sh
make -C rtl primer-stock-test FLASH=/path/to/flash.rom CARD=/path/to/card.img \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
make -C rtl primer-stock FLASH=/path/to/flash.rom \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

The Verilator test uses the board's SPI and serial pins and models the DDR3
application port with separate 60 MHz CPU and 99.5625 MHz application clocks.
It captures the original 240×208 splash from the RGB scanout in
`rtl/build/primer-stock/splash.pgm` and verifies that the original loader
opens `kernel.elf` and executes its first instruction from external RAM at
`0x10000800`.

For the full firmware test, run the same command with
`primer-stock-ui-test`. It checks the RGB scanout against the reference
emulator at the stock search keyboard, on the search results, and on the
first screen of the open article. The test types and taps through the modeled
GT911 panel on the I²C pins. Set `PRIMER_QUERY` to change the query and
`PRIMER_RESULT_ROW` to select a visible result, numbered 1 through 5 from the
top. The defaults are `apple` and row 2. Set `PRIMER_UI_DIR` to save each
query's reference images and final RTL frame in its own directory.

The test reports total CPU clocks and the intervals from the final search
key and the article tap to the matching frames. It checks the guest frame
buffer every millisecond and also waits for a complete matching panel scan.
The `Frame buffer held` lines give the first interval and the `Stock` lines
the second, which ends up to one 15 ms panel frame later.
The `Profile` lines break each interval down into instruction retirement,
DDR3 fetch and data stalls, local RAM and MMIO stalls, sleep, and other CPU
cycles. SD SPI activity counts clocks with the card selected and the SPI
engine shifting. It can overlap any CPU category. `sd_blocks` and `ddr_reads`
count reads in each interval. The `Execute` lines count what the execute
stage did with each cycle. The final frame is
`rtl/build/primer-stock/ui.pgm`. Set `PRIMER_DDR3_READ_CLOCKS` in the
environment to change the modeled DDR3 read latency from its default of
five application clocks.

`primer-stock` builds `rtl/build/primer-stock-splash.fs` with the open FPGA
tools. On the Dock, load it into SRAM and insert the original microSD card.

```sh
openFPGALoader -b tangprimer20k -m rtl/build/primer-stock-splash.fs
```

The USB serial settings are 57600 baud, 8N1. This build stalls at the first
ordinary external RAM access and lights the second LED. It runs the CPU
from the 27 MHz board clock, and nextpnr estimates a maximum of 66.45 MHz.
Hardware operation has yet to be verified.

## Build with onboard DDR3

The `primer-stock-ddr3` target uses Gowin EDA and the DDR3 IP and PLL from
Sipeed's [Primer 20K board test](https://github.com/sipeed/TangPrimer-20K-example/tree/main/Lite-bottom_test_project/test_board).
The installed nextpnr Gowin backend couldn't place the GW2A-18C `DQS`
primitive in a standalone probe. The DDR3 target instantiates the FPGA's
internal block RAM in hold-on-write mode to keep the CPU and display ports
on the same memory.

```sh
make -C rtl primer-stock-ddr3 FLASH=/path/to/flash.rom \
  GOWIN_DDR3_EXAMPLE=/path/to/TangPrimer-20K-example/Lite-bottom_test_project/test_board \
  GW_SH=/path/to/gw_sh \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

A second PLL multiplies the 27 MHz board clock by 20/9, so the CPU, the
peripherals, and the panel logic run at 60 MHz, the clock of the original
S1C33E07. The panel's 10 MHz dot clock is the CPU clock divided by six. Gowin EDA
1.9.11.03 routed the build with zero setup or hold violations. Its timing
report estimates 60.157 MHz for the CPU clock and 101.538 MHz for the
99.562 MHz DDR3 application clock. With `flash002.rom`, the design uses
14,879 of 20,736 logic resources and 40 of 46 block RAMs. Repeated routes of one design vary by about 1.5 MHz, so
route again after a source change and check the timing report.
`ddr3.tcl` selects Gowin placement option 1, which routed the DDR3
application clock 1.6 to 8.6 MHz above its constraint in three runs;
`PRIMER_DDR3_PLACE` selects another option. `PRIMER_DDR3_RUN=syn` stops
after synthesis, about 75 seconds, and leaves LUT and register counts by
module in `impl/gwsynthesis/primer-stock-ddr3_syn_rsc.xml` under the run
directory.

The GPIO, interrupt controller, clock, and SDRAM registers without an
effect on the board are kept in distributed RAM (`wikireader_reg_ram.sv`)
and read back from it. A reset rewrites that RAM with the reset values over
64 clocks, the length the top level holds reset after the button's release.

Insert the original WikiReader microSD card or a spare card with a copy of
its image. Connect the Dock's USB JTAG/UART port, check that the programmer
can see the FPGA, and load the full bitstream into SRAM.

```sh
openFPGALoader -b tangprimer20k --detect
openFPGALoader -b tangprimer20k -m rtl/build/primer-stock-ddr3.fs
```

Open the Dock's USB serial console at 57600 baud, 8N1, then press S0 to
capture the boot from reset.
The original loader prints `load: kernel.elf` and `EXEC: 268437504` before
starting the kernel. The display should then reach the stock search keyboard.
Type `apple` on the panel to check the touch input and card data together.
Physical DDR3 calibration, boot, and touch still need verification.

### Memory system

Guest RAM at `0x10000000` is 32 MiB of the DDR3 behind a 16 KiB
direct-mapped cache with 1,024 lines of 16 bytes, one DDR3 burst each. The
1 Gbit x16 device has 13 row bits, so the lower and upper 16 MiB map to
separate banks and the controller's extra row bit stays clear.

- The fetch port and the data port read the cache through separate block
  RAM ports and share every line. A hit answers in the cycle after the
  request on either port.
- A store updates a cached line and goes to DDR3 through a write-combining
  buffer, so consecutive stores to one line cost one burst. A store miss
  leaves the cache unchanged.
- After a fill for the fetch port, the following line is read ahead into a
  one-line buffer, and a fetch miss on that line is filled from the buffer.
- A line displaced by a fill for the data port stays readable by the fetch
  port in a one-line buffer, so a loop and its data can share an index.
- Requests and bursts cross between the CPU and application clocks through
  a toggle handshake.

The internal RAM areas are block RAM with one port for fetch and video and
one for data, so a load or store there takes one cycle beside the fetch.
Peripheral registers answer in three cycles. The SD DMA engine shares the
data port and has priority over the CPU.

Run `make -C rtl primer-ddr3-test` to drive both cache ports with 200,000
random loads and stores and concurrent fetches over lines that displace
each other, against a byte model, with stalled DDR3 commands and varying
read latency.
[SK hynix DDR3 datasheet](https://dl.sipeed.com/fileList/TANG/Primer_20K/07_Chip_manual/sk_hynix.pdf#page=9).

A separate digital simulation connected the Gowin controller's DDR3 pins
to a Micron 1 Gbit x16 memory model, and the controller completed
calibration there. That simulation predates the cache. The cache has been
run only against the application-port models in the tests above.

## Runtime peripherals

The board fabric implements the timer cascade, interrupt priorities and
flags, and wake from HALT. Its SDRAM register shim acknowledges the
firmware's self-refresh request while the DDR3 controller continues to
refresh memory. Run `make -C rtl primer-runtime-test` to check timer,
serial, and button interrupts.

| Dock key pin | WikiReader function |
| --- | --- |
| T10 | Reset |
| T3 | Random |
| T2 | Search |
| D7 | History |

The reference LCD's RGB flex has four pins for a resistive touch sensor.
For touch input, the DDR3 build supports a **3.3 V GT911 capacitive touch
panel** on Dock connector J4. Use a panel configured for 480×272 coordinates
with X increasing to the right and Y increasing down. The panel and cable
need to match this wiring, with I²C pull-ups to 3.3 V. Connect with power off.

| J4 pin | Touch panel signal |
| --- | --- |
| 1 | Reset, active low |
| 2 | 3.3 V |
| 3 | Ground |
| 4 | INT and I²C address strap |
| 5 | SDA |
| 6 | SCL |

Check the six-pin flex against the table before connecting it. For example,
the Maxen MX-B43NR40-IG32H-CTP01 touch flex puts SCL on pin 5 and SDA on
pin 6. With that flex, cross pins 5 and 6 and wire pins 1 through 4 straight.
The Maxen module's LCD timing and physical operation still need verification.
[Maxen touch pinout](https://maxen-lcddisplay.com/product/4-3-inch-tft-lcd-touch-screen/#tech-specs).

The FPGA translates the first contact inside the centered 240×208 image
into the original WikiReader touch protocol. Run `make -C rtl primer-touch-test`
to exercise GT911 probing, drags, release, and UART fallback. The touch
bridge is part of the routed 60 MHz build. Physical
touch-panel operation still needs verification.

If the startup probe doesn't find a GT911, the DDR3 build accepts the
original CTP serial protocol on Dock PMOD J14 pin 8 (P8, `MIC_DAT0`).
Use a 3.3 V UART transmitter at 9600 baud, 8N1 and share ground through
pin 3 or 4. Each packet starts with `aa`, followed by the high and low
seven-bit parts of twice the guest X and Y coordinates, then `01` for
down or `00` for up.
[Sipeed Dock schematic](https://dl.sipeed.com/TANG/Primer_20K/02_Schematic/).

The captured stock firmware reads the SD card through programmed I/O.
Newer Grifo builds use the SD DMA registers, which the build includes
unless `PRIMER_SD_DMA=0` is set.
The SD driver uses HSDMA2 for queued word transmit, HSDMA3 for receive to
RAM, and receive-triggered IDMA channel `0x24` for byte transfers. The
Linux SD host driver uses the same two HSDMA channels with 32-bit register
writes and 24-bit counts. The CPU
and DMA share the same memory interface so reads observe completed DMA writes.
Run `make -C rtl primer-sd-dma-test` to check the register and transfer
sequences with memory and SPI backpressure.

## Performance

All timings in this section come from simulation of the routed design at
its 60 MHz CPU clock, with a DDR3 model that answers a read after five
application clocks. The board has yet to run on a bench. The comparison
column is the repository's calibrated model of the original 60 MHz
hardware running the same flash dump and card image.

### Wikivoyage article with a photo

The workload uses the repository's ZIM reader with the original
`wikivoyage_en_all_maxi_2026-06.zim`. The archive in the test card matched
all 1,139,962,802 bytes on the source card (SHA-256
`3e409218d19b25285b894f5925fe8b52181d02d2ff9d4c0c7a93ee8a03443591`).
The test card auto-launches the ZIM reader from a one-entry `init.ini` and
offers Wikivoyage as its sole archive. The test boots, types `paris`, and
taps the first result.

| Paris workload | Original hardware model | Primer at 60 MHz | Primer with 16-clock DDR3 reads |
| --- | ---: | ---: | ---: |
| Reset to matching keyboard | 1,476 ms | 882 ms | 886 ms |
| Last key to matching search results | 269 ms | 264 ms | 264 ms |
| Tap to matching article frame with photo | 3,262 ms | 1,568 ms | 1,622 ms |

Both columns sample the guest frame buffer every millisecond and report
the first match. The Primer's final frame is byte-identical to the
reference photo frame, and the run read 525 SD blocks from the tap. The
search interval is paced by the guest's timers: the Primer spends 21% of it
asleep, and it takes 15,845,984 CPU clocks in every variant measured. The
last column triples the modeled DDR3 read latency.

| Interval | Cycles | Retired | DDR3 fetch wait | DDR3 data wait | Local wait | Sleep | Other | SD SPI active |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Boot to keyboard | 54,054,016 | 77.0% | 0.3% | 0.5% | 5.7% | 0.0% | 16.4% | 42.0% |
| Last key to results | 17,144,100 | 53.2% | 5.0% | 0.6% | 0.8% | 21.1% | 19.3% | 0.4% |
| Tap to article with photo | 96,099,000 | 74.9% | 0.6% | 5.2% | 4.2% | 3.8% | 11.3% | 8.8% |

The cycle counts in this table run to the complete matching panel scan.
SD activity can overlap retirement and stalls, so the last column is an
independent measurement.

### Stock firmware and card

The captured card's `PEDIA.IDX` header lists 3,054,742 entries. Its 27
article data files total 4.29 GB. Each run below boots stock firmware from
that card image, issues the query, and taps the result that opens the named
article. All three frames matched the reference emulator in each run.

Reset to the search keyboard takes 643 ms on the Primer and 1,364 ms on the
original hardware model.

| Query | Result row | Final key to results, original | Primer | Tap to first article screen, original | Primer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Apple | 2 | 406 ms | 183 ms | 872 ms | 271 ms |
| Earth | 2 | 548 ms | 183 ms | 1,079 ms | 316 ms |
| Alan Turing | 1 | 651 ms | 187 ms | 821 ms | 252 ms |
| Quokka | 1 | 646 ms | 181 ms | 401 ms | 166 ms |

### Linux

The repository's C33 Linux boots on the board model from a card holding
Grifo, the launcher, `linux.app`, and `linux.img`, with
`linux.ico : linux.app loglevel=7` as the only `init.ini` line. The kernel
probes the timers, serial ports, display, touch panel, watchdog, and SD
host, mounts the card, replays the ext4 journal of `linux.img`, and starts
BusyBox init. The console prints `C33 BusyBox shell ready on ttyEP0`
5.62 s after reset. The original hardware model prints that line after
8.01 s with the same card.

Linux keeps its frame buffer in external memory. At the start of each scan
line the cache fetches the row's two 16-byte memory lines into a display
row buffer, behind CPU requests, and the panel shifts the row out of that
buffer. With `wr.selftest` on the kernel command line the board model
reaches `HARDWARE PASS` and reads the battery and thermistor channels. An X
session started from the serial console draws twm, xterm, and xeyes, and
taps on the xvkbd keys type into the xterm; the frame captured from the
panel pins is within 377 pixels of the reference emulator's screen.

```sh
(cd rtl && build/primer-stock/test --run 1500000000 \
    --until "C33 BusyBox shell ready on ttyEP0" "$CARD" linux.pgm)
```

`--run` keeps the guest going for a number of CPU clocks after kernel
entry, and `--until` ends the run when the console shows the text. Guest
writes to the card are kept in memory. `--type TEXT` sends text to the
serial console one second after the `--type-after MARKER` text appears, and
`--taps "x,y x,y"` taps the panel after `--taps-after MARKER`, spaced by
`--tap-spacing-ms`.

### Microbenchmarks

Run `primer-perf` to execute the original C33 microbenchmarks against the
same RTL core and cache.

```sh
make -C rtl primer-perf \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

The report compares simulated cycles per pass with measurements from a
60 MHz WikiReader. Set `PRIMER_PERF_MHZ` and `PRIMER_PERF_DDR_READ_CLOCKS` to
explore other CPU clocks and memory response times. The memory model
accepts application commands immediately and uses a fixed read latency.
The last column is the Primer's speed relative to the original hardware.

| Loop | Code in | Primer cycles/pass | Original cycles/pass | Relative speed |
| --- | --- | ---: | ---: | ---: |
| `alu` | External RAM | 12.00 | 15.00 | 125.0% |
| `alu` | Internal RAM | 12.00 | 21.15 | 176.3% |
| `wide` | External RAM | 20.00 | 60.00 | 300.0% |
| `wide` | Internal RAM | 20.00 | 33.30 | 166.5% |
| `load` | External RAM | 19.00 | 23.10 | 121.6% |
| `load` | Internal RAM | 19.00 | 28.35 | 149.2% |
| `store` | External RAM | 12.00 | 35.70 | 297.5% |
| `store` | Internal RAM | 12.00 | 45.15 | 376.3% |
| `long` | External RAM | 68.00 | 181.50 | 266.9% |
| `long` | Internal RAM | 68.00 | 106.50 | 156.6% |
| `ext2` | External RAM | 28.00 | 84.15 | 300.5% |
| `ext2` | Internal RAM | 28.00 | 49.50 | 176.8% |
| `loadseq` | External RAM | 29.34 | 40.05 | 136.5% |
| `storeseq` | External RAM | 12.00 | 23.75 | 197.9% |
| `loadseq8` | External RAM | 45.34 | 75.53 | 166.6% |
| `copyw` | External RAM | 35.87 | 123.60 | 344.6% |
| `copyloop` | External RAM | 11.53 | 27.47 | 238.2% |
| `lddisp` | External RAM | 20.00 | 67.05 | 335.3% |
| `f128` | External RAM | 134.00 | 349.50 | 260.8% |
| `f1024` | External RAM | 1030.00 | 2628.00 | 255.2% |

### Reproduce the Paris checkpoint

Use the existing read-only fixture at `rtl/build/paris-image/paris.dmg`
when available. To make a new fixture, follow the
[ZIM card instructions](../../../zim/README.md#create-a-card-image) with
only Wikivoyage and leave a single line in the fixture's boot-volume
`init.ini` containing `zim.ico : zim.app started-from-init`. Use a Grifo
build with SD DMA support to exercise the DMA path.

From the repository root, set `FLASH` and `CARD` to absolute paths for the
flash dump and fixture, and export `CROSS_COMPILE` with your toolchain prefix if
it's outside `PATH`. The commands below regenerate the reference frames
for this fixture. The photo capture runs beyond the first text paint.

```sh
root=$PWD
out="$root/rtl/build/paris-photo"
ref="$root/rtl/build/wremu-reference"
mkdir -p "$out/keyboard" "$out/search" "$out/photo"
make -C rtl build/wremu-reference
(cd "$out/keyboard" && "$ref" -V -e "$FLASH" -c "$CARD" -n 180000000 > run.log 2>&1)
(cd "$out/search" && "$ref" -V -e "$FLASH" -c "$CARD" -n 300000000 \
    -K 180000000,paris > run.log 2>&1)
(cd "$out/photo" && "$ref" -V -e "$FLASH" -c "$CARD" -n 510000000 \
    -K 180000000,paris -T 30,42,330000000 > run.log 2>&1)
```

Check that the reference image shows the full photo. The recorded
`photo/screen.pgm` has SHA-256
`59252a9a26d4cf22a5274e74d89c1645805a48b719fab50ccec10a94599a1b9a`.
Build and run the board model with the same three reference frames.
```sh
make -C rtl build/primer-stock/test build/primer-stock/boot.hex \
    build/primer-stock/ram.hex FLASH="$FLASH"
(cd rtl && build/primer-stock/test --query paris --result-row 1 "$CARD" \
    "$out/primer.pgm" "$out/keyboard/screen.pgm" "$out/search/screen.pgm" \
    "$out/photo/screen.pgm") > "$out/primer.log" 2>&1
cmp "$out/primer.pgm" "$out/photo/screen.pgm"
grep "Frame buffer held" "$out/primer.log"
```

Divide the three cycle counts by 60,000 for milliseconds. The timing
harness for the original hardware model starts each input sequence after a
matching frame and polls the next expected frame at 1 ms intervals. Its
measurements are under `rtl/build/paris-image` in the development
workspace.

### Where the remaining time goes

- **Timing margin.** The worst CPU setup path has 0.043 ns of slack at
  60 MHz. It runs from the fetch queue’s instruction bits through decode
  and fetch-request logic to the queue’s program counter.
- **Logic.** Reading peripheral registers back takes about 2,000 LUTs. The
  timer compare registers (about 400), the SD DMA registers, and the SPI
  registers are the largest remaining read paths.
- **Block RAM.** With `flash002.rom`, the design uses 11 blocks for flash,
  21 for the cache and internal RAM, and 8 for the DDR3 controller. That
  leaves 6 of the 46 blocks available. Flash usage depends on the dump.
- **Boot.** The SD card's SPI engine shifts during 42% of the boot
  interval, and the stock loader reads the card through programmed I/O.
- **Branches.** Conditional forward branches are predicted not taken and
  backward ones taken. The `Execute` profile lines report the cycles lost
  to redirects.

Run `test test-random test-compiled primer-display-test primer-runtime-test
primer-touch-test primer-ddr3-test primer-sd-dma-test primer-perf` before
workload comparisons, and compare boot, search, and photo latency on the
full-board simulator after any change that routes. Keep route runs and
full-board sims to two concurrent jobs at most.
