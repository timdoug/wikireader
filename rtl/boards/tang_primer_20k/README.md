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
lists 21 V at 20 mA for the backlight. The FPGA uses Sipeed's 9 MHz pixel
clock, 525 clocks per line, and 286 lines per frame. The panel measures the
back porches from the falling sync edges, giving 43 clocks and 12 lines.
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
meets the 27 MHz board clock with an estimated maximum of 37.79 MHz.
Hardware programming and the physical panel have yet to be tested.
The [vendor examples and pinout](https://github.com/sipeed/TangPrimer-20K-example)
document the display and DDR3 connections.

## Run the stock loader

Supply a 64 KiB WikiReader boot flash dump and an image of the original
microSD card. The build embeds a read-only copy of the flash in block RAM.
It stores up to 128 distinct non-erased 256-byte pages. The replacement
reset ROM reads the first boot sector from SPI flash offset 1 and jumps to
the original code.

```sh
make -C rtl primer-stock-test FLASH=/path/to/flash.rom CARD=/path/to/card.img \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
make -C rtl primer-stock FLASH=/path/to/flash.rom \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

The Verilator test uses the board's SPI and serial pins and models the DDR3
application port with the Dock's separate 27 MHz and 99.5625 MHz clocks.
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
key and the article tap to the matching frames.
The `Profile` lines break each interval down into instruction retirement,
DDR3 fetch and data stalls, local RAM and MMIO stalls, sleep, and other CPU
cycles. SD SPI activity counts clocks with the card selected and the SPI
engine shifting. It can overlap any CPU category. `sd_blocks` and `ddr_reads`
count reads in each interval.
The final frame is
`rtl/build/primer-stock/ui.pgm`.

The captured card's `PEDIA.IDX` header lists 3,054,742 entries. Its 27
article data files total 4.29 GB. Each run below boots stock firmware from
that card image, issues the query, and taps the result that opens the named
article. All three frames matched the reference emulator in each run.

| Query | Result row | Final key to results at 27 MHz | Tap to first article screen at 27 MHz | SD blocks after tap |
| --- | ---: | ---: | ---: | ---: |
| Apple | 2 | 401 ms | 767 ms | 62 |
| Earth | 2 | 518 ms | 934 ms | 59 |
| Alan Turing | 1 | 502 ms | 734 ms | 43 |
| Quokka | 1 | 584 ms | 384 ms | 19 |

These four runs use `PRIMER_CACHE_LINES=256`. The search and open intervals
include the guest's input handling and the panel scanout model. With the
cache disabled, Earth took 1,118 ms to open and Quokka took 434 ms. Their
SD block counts after the tap matched the cached runs. DDR3 reads in that
interval fell from 2,423,066 to 427,865 for Earth and from 628,897 to
87,890 for Quokka when the cache was enabled.

With the same captured firmware and card images, instruction burst buffering
cut the simulated cycles to the keyboard from 124,774,663 to 98,648,563.
Overlapping fetch with execution, caching DDR3 data, and reusing the internal
RAM read word brought it to 54,954,913 cycles. Posting DDR3 writes cut that
to 52,252,213 cycles. Looking up instructions during data accesses and
reading internal RAM one word ahead brought it to 47,297,263 cycles,
about 1.75 seconds at 27 MHz. These counts use the simulated DDR3
application port.

Run `primer-perf` to execute the original C33 microbenchmarks against the
same RTL core and DDR3 bridge.

```sh
make -C rtl primer-perf \
  CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
```

The report compares simulated cycles per pass with measurements from a
60 MHz WikiReader. It covers arithmetic, instruction-fetch bandwidth,
repeated and streaming data accesses, and memory copies. The FPGA model
defaults to the 27 MHz board CPU clock and five application clocks for
a DDR3 read. Set `PRIMER_PERF_MHZ` and `PRIMER_PERF_DDR_READ_CLOCKS` to
explore other CPU clocks and memory response times. The memory model
accepts application commands immediately and uses a fixed read latency.

`PRIMER_PIPELINED=1` enables the experimental instruction queue and operand
stage. `PRIMER_DECODE_AFTER_FETCH=1` decodes from the registered instruction
word on the execution side of the fetch boundary. This leaves the memory
handshake and retirement schedule in place. `PRIMER_CACHE_LINES=256` adds a
4 KiB direct-mapped cache behind the existing DDR3 line buffers. Change one
option at a time to isolate its effect on `primer-perf`, `primer-stock-ui-test`,
and `primer-stock-ddr3`.
Changing a setting selects separate simulation and routing artifacts.
Run `test test-compiled` with the selected CPU and `primer-ddr3-test` with
the selected cache before comparing performance.

On the captured card, the 4 KiB cache reduced keyboard startup from
46,846,813 to 45,495,463 cycles, search from the final key from 11,723,850
to 10,822,950 cycles, and article opening from the tap from 24,325,650 to
20,722,050 cycles. The count through the article frame fell from 4,829,415
to 878,592 DDR3 reads. Both builds matched the reference frames. Full Gowin
routing estimated 26.974 MHz CPU and 98.658 MHz DDR3 application clocks
for the baseline, compared with 25.330 MHz and 87.330 MHz with the cache.
The cache build used 42 of 46 block RAMs versus 37 for the baseline.
Both timing reports have setup violations at the board's configured clocks.

The pipeline prototype took 52,252,213 cycles to reach the keyboard,
13,976,100 cycles from the final key to results, and 27,478,800 cycles to
open the article. Its full build routed at an estimated 24.843 MHz CPU and
79.097 MHz DDR3 application clock. Combining the pipeline with the cache
took 49,999,963, 12,624,750 and 23,875,200 cycles at the same checkpoints.
The combined build left 54 nets unrouted with the default placement and
35 with `PRIMER_DDR3_PLACE=1`. A repeat route of the baseline with both
experiment flags off estimated 21.342 MHz CPU and 73.170 MHz DDR3 application
clock. These results compare simulated work and routed estimates. They
don't establish an operating frequency for a physical board.

The stock simulation gave this cycle profile with the 4 KiB cache enabled.
SD activity can overlap retirement and stalls, so the last column is an
independent measurement.

| Interval | Cycles | Retired | DDR3 fetch wait | DDR3 data wait | Local wait | Sleep | Other | SD SPI active |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Boot to keyboard | 45,495,463 | 59.8% | 3.6% | 2.2% | 10.7% | 0.0% | 23.6% | 15.3% |
| Last key to results | 10,822,950 | 49.4% | 11.6% | 9.6% | 3.6% | 2.8% | 22.9% | 15.7% |
| Tap to Apple article | 20,722,050 | 51.8% | 7.8% | 9.3% | 1.0% | 5.1% | 25.0% | 5.0% |

`primer-stock` builds `rtl/build/primer-stock-splash.fs` with the open FPGA
tools. On the Dock, load it into SRAM and insert the original microSD card.

```sh
openFPGALoader -b tangprimer20k -m rtl/build/primer-stock-splash.fs
```

The USB serial settings are 57600 baud, 8N1. This build stalls at the first
ordinary external RAM access and lights the second LED. The bitstream meets
the 27 MHz board clock. Hardware operation has yet to be verified.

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

The V7 build before the instruction buffer was added met the 27 MHz CPU clock
and the 99.562 MHz DDR3 application clock in Gowin EDA 1.9.10.03. Its timing
report gives maximum frequencies of 28.461 MHz and 109.429 MHz respectively,
with zero setup or hold violations.

With interrupt arbitration separated from the fetch address and data muxes,
Gowin EDA 1.9.11.03 estimated 28.466 MHz for the CPU and 107.887 MHz for the
DDR3 application clock. The 4 KiB cache build estimated 27.926 MHz and
109.918 MHz respectively. Both builds passed setup and hold at the
configured clocks. The cached build kept the 20,722,050-cycle result from
tapping Apple to displaying the article and matched the stock reference
frames in simulation.

The cached build with `PRIMER_DECODE_AFTER_FETCH=1` estimated 28.146 MHz for
the CPU and 105.135 MHz for the DDR3 application clock, with zero setup or
hold violations. It matched every stock UI profile count and reference
frame. The CPU critical path moved from the fetch return and decode to
operand selection and ALU writeback. The bitstream uses the same 27 MHz
CPU clock.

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

The DDR3 bridge maps 32 MiB from guest address `0x10000000` onto aligned
16-byte bursts. The 1 Gbit x16 device has 13 row bits, so the bridge maps
the lower and upper 16 MiB to separate banks and keeps the controller's
extra row bit clear. It handles byte, halfword, and word loads and stores
across the CPU and DDR3 clocks. The bridge keeps two 16-byte instruction
lines and one data line in the CPU clock domain. The CPU can look up its next
instruction there during execution. A store invalidates matching lines, so
code or data patched by the guest is visible on its next access.
Run `make -C rtl primer-ddr3-test` to check bank separation, byte masks,
delayed calibration, stalled commands, and instruction buffer coherence
under Icarus Verilog.
[SK hynix DDR3 datasheet](https://dl.sipeed.com/fileList/TANG/Primer_20K/07_Chip_manual/sk_hynix.pdf#page=9).

A separate digital simulation connected the Gowin controller's DDR3 pins
to a Micron 1 Gbit x16 memory model. The controller completed calibration,
and the bridge kept two words 16 MiB apart distinct through masked writes
and readback. The simulation used an accelerated model of the Gowin delay
taps and in-memory storage for the simulated DRAM.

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
bridge meets the 27 MHz board clock in an isolated FPGA build. Physical
touch-panel operation still needs verification.

If the startup probe doesn't find a GT911, the DDR3 build accepts the
original CTP serial protocol on Dock PMOD J14 pin 8 (P8, `MIC_DAT0`).
Use a 3.3 V UART transmitter at 9600 baud, 8N1 and share ground through
pin 3 or 4. Each packet starts with `aa`, followed by the high and low
seven-bit parts of twice the guest X and Y coordinates, then `01` for
down or `00` for up.
[Sipeed Dock schematic](https://dl.sipeed.com/TANG/Primer_20K/02_Schematic/).

The captured stock firmware reads the SD card through programmed I/O.
`PRIMER_SD_DMA=1` enables the SD DMA registers for newer Grifo builds.
The SD driver uses HSDMA2 for queued word transmit, HSDMA3 for receive to
RAM, and receive-triggered IDMA channel `0x24` for byte transfers. The CPU
and DMA share the same memory interface so reads observe completed DMA writes.
Run `make -C rtl primer-sd-dma-test` to check the register and transfer
sequences with memory and SPI backpressure.

## Performance handoff

Use `PRIMER_CACHE_LINES=256 PRIMER_DECODE_AFTER_FETCH=1` as the routed
reference. It has the instruction and data burst buffers, sequential
prefetch, posted DDR3 writes, and a 4 KiB cache. In Gowin 1.9.11.03 it passed
setup and hold at 27 MHz CPU and 99.562 MHz DDR3 application clocks. The
handoff rebuild estimated limits of 28.292 and 107.452 MHz and used 42 of
46 block RAMs. The local timing report is under
`rtl/build/primer-stock-gowin-handoff-cache256/impl/pnr`.
Use the captured stock firmware and the four article searches above to
check this path. The pipeline prototype is a separate experiment. It
matched the stock frames, but took more cycles than the cached multicycle
core on Apple.

The photo workload uses the repository's ZIM reader with the original
`wikivoyage_en_all_maxi_2026-06.zim`. The archive in the test card matched
all 1,139,962,802 bytes on the source card (SHA-256
`3e409218d19b25285b894f5925fe8b52181d02d2ff9d4c0c7a93ee8a03443591`).
The test card auto-launches the ZIM reader from a one-entry `init.ini` and
offers Wikivoyage as its sole archive. Use the same card image and firmware
for each A/B run. Keep the archive unchanged and retain the normal reader
path for image decoding and display.

| Paris workload | 60 MHz C33 reference model | 27 MHz Primer model with 4 KiB cache and DMA | Same Primer model with early RAM |
| --- | ---: | ---: | ---: |
| Reset to matching keyboard | 1,476 ms | 2,152 ms | 2,152 ms |
| Last key to matching search results | 269 ms | 551 ms | 551 ms |
| Tap to matching article frame with photo | 3,262 ms | 5,022 ms | 4,788 ms |

The reference model and Primer used the same flash dump and read-only test
card. The C33 reference sampled the framebuffer every millisecond and
reported the first match. With the same tap, text matched at 1,307 ms and
the photo region matched at 3,261 ms. The Primer measured complete RGB
scanout frames using the modeled DDR3 application port. The two Primer
variants matched all three reference frames. The image run read 525 SD
blocks from the tap in both variants, and Grifo reported seven successful
startup DMA blocks. These are timings from simulation. Use the same
checkpoints on physical hardware when it becomes available.

`PRIMER_EARLY_RAM=1` starts internal RAM loads and stores during execution
and starts the next instruction read during the response cycle. It saved
6,306,300 cycles on Paris, including about 5.94 million fewer local wait
cycles. Gowin left 379 nets unrouted with the cache and DMA. With decode
after fetch and programmed SD I/O, the early RAM design routed at an
estimated 19.273 MHz CPU and 90.612 MHz DDR3 application clock, below both
targets. DMA alone also needs timing work. The uncached DMA layout routed
with setup violations and tested cached layouts had unrouted nets. Both
experiments stay opt-in.

### Reproduce the full-photo checkpoint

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
Build and run each option in turn, with the same three reference frames.

```sh
(
    set -e
    for variant in cache256-sd-dma cache256-sd-dma-early-ram; do
        case "$variant" in
            *-early-ram) early=1 ;;
            *) early=0 ;;
        esac
        test="build/primer-stock/test-$variant"
        make -C rtl "$test" build/primer-stock/boot.hex build/primer-stock/ram.hex \
            FLASH="$FLASH" VERILATOR_JOBS=1 PRIMER_CACHE_LINES=256 \
            PRIMER_SD_DMA=1 PRIMER_EARLY_RAM="$early"
        (cd rtl && "$test" --query paris --result-row 1 "$CARD" "$out/$variant.pgm" \
            "$out/keyboard/screen.pgm" "$out/search/screen.pgm" "$out/photo/screen.pgm") \
            > "$out/$variant.log" 2>&1
        cmp "$out/$variant.pgm" "$out/photo/screen.pgm"
    done
)
```

The original measurements and the temporary framebuffer timing harness
are under `rtl/build/paris-image` in the development workspace. Look for
`board-dma.log`, `early-ram.log`, and
`model-reference-same-flash/run.log`. The commands above reproduce the
frames and Primer timings. The C33 timing harness starts each input
sequence after a matching frame and polls the next expected frame at
1 ms intervals.

### Next performance work

1. **Close timing on the full board.** Rebuild the routed reference with
   `primer-stock-ddr3` and record the tool version, both clock reports,
   setup and hold results, and utilization. Profile the SD DMA build with
   the same cache and start by registering the DMA request at the bus
   handoff. Check the worst paths in
   `rtl/build/primer-stock-gowin*/impl/pnr/*_tr_content.html`. The early
   RAM result favors testing a smaller change that starts instruction
   reads on the RAM response cycle, then testing early data access
   separately.
2. **Measure boot storage time.** The Paris boot spent 22.1 million CPU
   clocks, or 0.82 s, with SD SPI shifting. That activity can overlap CPU
   work. Compare loader entry, keyboard readiness, SD blocks, and SPI
   active time when testing faster transfers after card initialization.
   Keep the stock boot files, archive, and user-visible startup sequence.
3. **Profile the remaining photo time.** Compare local RAM, DDR3, and
   retiring instructions between the matching frames. The hot-path
   opcode profile favored loads over shifts. Compare an actual staged
   pipeline with the same memory system, then repeat with the cache.
   Check prefix handling, delay slots, interrupts, and memory hazards with
   the differential tests. Invest in a larger cache, decoder acceleration,
   or other datapath changes when the measured stalls or instruction mix
   justify them.

Run `test test-compiled primer-display-test primer-runtime-test
primer-touch-test primer-ddr3-test primer-sd-dma-test` before workload
comparisons. Run `primer-ddr3-test` with both zero and 256 cache lines when
changing the bridge. Use `primer-perf` to diagnose changes, and compare
boot, search, and photo latency on the full-board simulator with the
configured clocks that pass routing. Keep route runs and full-board sims
to two concurrent jobs at most.
