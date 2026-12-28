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

The Adafruit #1591's 40-pin ribbon fits J7 on the 3713 Dock. The power,
backlight, RGB and sync pins match. The current WikiReader bitstream drives
parallel RGB on J7. Its horizontal front porch is two pixel clocks, and
the #1591 specifies at least four. A picture on this combination still
needs a bench test. [Panel pinout and timing, pp. 5–8](https://cdn-shop.adafruit.com/product-files/1591/Datasheet.pdf#page=5)
· [Display timing in RTL](panel_480x272.sv)

The Dock doesn't connect the panel's four analog touch contacts on J7
(pins 37–40) to a resistive touch controller. Its separate J4 touch
interface supports a digital GT911. The custom WikiReader carrier routes
those four contacts to a TSC2007 and needs its own bitstream to read it.
[Dock schematic, sheet 6](https://www.scribd.com/document/755071776/Tang-Primer-20K-Dock-3713-Schematics)
· [Carrier connections and bring-up](../../../Circuits/primer20k-adafruit1591/README.md)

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

The test reports total CPU clocks and the interval from the article tap
to the matching frame. It checks the guest frame
buffer every millisecond and also waits for a complete matching panel scan.
The `Frame buffer held` line gives the first interval and the `Stock` line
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

For the full WikiReader with an open controller, PHY and FPGA toolchain,
see [Full WikiReader with open DDR3](#full-wikireader-with-open-ddr3).

### Gowin DDR3 IP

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

In the earlier RGB panel build, a second PLL multiplied the 27 MHz board
clock by 20/9 to run the CPU, peripherals and panel logic at 60 MHz.
The panel's 10 MHz dot clock was the CPU clock divided by six. Gowin EDA
1.9.11.03 routed the build with zero setup or hold violations. Its timing
report estimates 60.157 MHz for the CPU clock and 101.538 MHz for the
99.562 MHz DDR3 application clock. With `flash002.rom`, the design uses
14,879 of 20,736 logic resources and 40 of 46 block RAMs. Repeated routes of one design vary by about 1.5 MHz, so
route again after a source change and check the timing report.
These results predate the HDMI output. The XGA version of `ddr3_top.sv`
hasn't been routed in Gowin EDA.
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

### Full WikiReader with open DDR3

The `primer-stock-open-ddr3` target builds the C33 CPU, cache, SD DMA
and DDR3 controller with Yosys, nextpnr and patched Apicula. The board
image leaves out the RGB panel and touch interface (`PANEL(0)` in
`ddr3_top.sv`) and shows the guest screen on the Dock HDMI connector
(`HDMI(1)`). The guest console is the serial port. The simulations keep
the panel and touch interface. The PHY uses the GW2A's ordinary OSER4 and IDES4 blocks.
The C33 is a SystemVerilog processor synthesized into FPGA logic. Its
registers, ALU and instruction decoder execute the guest's instructions.
The DDR3 scheduler, initialization logic and PHY come from Patrick Suggate's
MIT-licensed Verilog, with the Dock changes in this repository.
[Pinned controller source and license](https://github.com/psuggate/misc-verilog-cores/tree/de7e454a00e9e4a1b3c1a36abd75f550c6450fed)

The cache presents one 16-byte line. The controller turns it into a BL8
transfer on the x16 bus, carrying two byte masks on each memory edge. It
exposes all 128 MiB of DDR3 at `0x10000000` through `0x17ffffff`.

#### One card for the WikiReader, OneChipBook and Primer

Use the same Grifo card and Linux files on all three machines. Update
`linux.app` once with the kernel from `make -C linux kernel`. The existing
`linux.img`, launcher and boot arguments still work. The Primer reports
`0x5751` in the upper half of `SDRAMC_CTL` (`0x00301604`), matching
`wremu --ram-mib 128`. The low half retains the loader's settings, so the
MBR still prints `RAM: 32768kB` and earlier kernels use the low 32 MiB.
With both updates the Linux log says `C33 memory: 128 MiB of SDRAM at
10000000`. The kernel uses the ordinary controller settings on a WikiReader
or OneChipBook. A bootloader-supplied device tree with a memory node
still takes precedence.

The extended range covers instructions, data, SD DMA, classic LCD reads
and native scanout. The 16 KiB cache and original internal RAM keep their
sizes. The legacy vendor DDR3 build still exposes 32 MiB.

#### Verification of the 128 MiB build

One Grifo test card reached the BusyBox shell in three software models.
Linux reported 32 MiB on the original WikiReader and OneChipBook models
and 128 MiB on the Primer model. Both FPGA models used a simulated
display register for the 1024×768 X11 window checks. On the Primer model,
Linux also read back a marker written 40 MiB into a file in tmpfs.
The previous kernel booted on that model and reported 32 MiB.

The open DDR3 RTL boot test reached Grifo's first instruction from SD.
Separate RTL tests covered the [RAM and display paths](#board-timing-and-peripherals).
The [Linux and X11 RTL results](#linux-and-x11-on-the-16-kib-build)
below are from the earlier 60 MHz configuration.

On a physical Dock, first run the [128 MiB DDR3 bench](#ddr3-bench-test-on-the-dock).
Then load the full build, check the Linux memory line over serial at
57600 baud, and verify the scaled launcher, native `startx` desktop and
USB mouse after a cold boot. These checks are still pending.

#### Build the open DDR3 image

Build the boot flash from the repository's C sources with
`make mbr SERIAL_NUMBER=OpenWikiReader` in
the repository root. This generates `samo-lib/mbr/flash.rom`. A 64 KiB
factory dump also works. The reset ROM comes from `boot.c`. The SD image
supplies the guest kernel, applications and articles separately.

From `rtl/`, put OSS CAD Suite on your path, then prepare the tool and
controller checkouts. The build extracts the pinned controller revision
and applies the Dock patch in its build directory.

```sh
mkdir -p build
git clone https://github.com/YosysHQ/apicula build/open-ddr3-apicula
git -C build/open-ddr3-apicula checkout --detach 2b32dffbbb0cb0d88b0b3f5e62e5e819d1f0889a
git -C build/open-ddr3-apicula apply "$PWD/boards/tang_primer_20k/apicula-sstl15.patch"
PYTHONPATH= tabbypy3 -c 'from importlib.resources import files; from shutil import copy; [copy(files("apycula") / f"{d}.msgpack.xz", "build/open-ddr3-apicula/apycula/") for d in ("GW2A-18", "GW2A-18C")]'
git clone https://github.com/psuggate/misc-verilog-cores build/ddr3-lite-src
export OPEN_DDR3_SOURCE="$PWD/build/ddr3-lite-src"
export PYTHONPATH="$PWD/build/open-ddr3-apicula"
export CROSS_COMPILE=../host-tools/toolchain-c33/work/install/bin/c33-epson-elf-
export FLASH=../samo-lib/mbr/flash.rom
make primer-stock-open-ddr3
make primer-ram-size-test primer-sd-dma-test native-video-test
make primer-open-ddr3-memory-test
make primer-stock-open-ddr3-test CARD=/path/to/wikireader-card.img
make primer-stock-open-ddr3-ui-test CARD=/path/to/wikireader-card.img PRIMER_QUERY=paris PRIMER_RESULT_ROW=1
```

The image is `build/primer-open-ddr3/wikireader.fs`. The HDMI PLL
multiplies the Dock's 27 MHz oscillator by 12 to give the serializers
324 MHz. One CLKDIV divides that clock by five for both the CPU and
the pixels. At 64.8 MHz, the 1344×806 raster gives 59.82 Hz. The 16-bit
timers still count at 60 MHz with the guest PLL selected. The console
and touch links use the physical clock to maintain 57600 and 9600 baud.
The USB PHY supplies its own 60 MHz clock. SPI scales with the CPU,
so the fastest SD clock is 16.2 MHz. The panel-based software benchmarks
below used the previous 60 MHz CPU clock.

The memory PLL produces
27 × 29 / 4 MHz for the serializers and divides that by two for DDR CK.
The 99.5625 MHz clock in the Gowin build is its DDR IP application clock.
The build checks the clock parameters, both data-bank settings, the
address/control bank, all 47 DDR pads and the three Dock button pads.
It requires a successful nextpnr timing check before packing. Apicula's
reverse-engineered GW2A-18 device database comes from OSS CAD Suite. Its
database generation also uses vendor data files. The build doesn't invoke
Gowin EDA or load its encrypted DDR core. The FPGA silicon remains
proprietary. [Apicula source and database provenance](https://github.com/YosysHQ/apicula/tree/2b32dffbbb0cb0d88b0b3f5e62e5e819d1f0889a)

The Primer builds use Apicula's GW2A-18C family. The chip marking,
GW2A-LV18PG256C8/I7, is the same for both die revisions, and the Apicula
Primer 20K examples use GW2A-18. On the Dock, the block RAM test, the
DDR3 bench and the C33 image at 27 MHz ran correctly with either database.
At 60 MHz, the GW2A-18C image booted Grifo from the card, and the GW2A-18
image misread the boot flash menu and failed to read `kernel.elf`. The
patch gives the GW2A-18 class the SSTL15 and OSER4 handling of the
GW2A-18C class, so either family builds. The fuse check reads the DDR pads
with the GW2A-18C database.

Set the serial port to 57600 baud before loading a bitstream, or the
first lines are received at the wrong rate and look like corrupted
output. `serial_run.py` sets and checks the port speed, loads the
bitstream into SRAM and records the serial output:

```sh
python3 boards/tang_primer_20k/serial_run.py build/primer-open-ddr3/wikireader.fs \
  --seconds 30 --out serial.log
```

The port and cable follow the BL702 firmware on the Dock: the open
DirtyJTAG firmware in `bl702/` shows up as `/dev/cu.usbmodem*` and loads
with `-c dirtyJtag`, and the factory firmware as `/dev/cu.usbserial-1101`
with `-b tangprimer20k`. Use `--speed` to override the console baud rate for other images.

#### Measuring logic usage

From `rtl/`, with the flash, toolchain and controller paths set as above,
run `make primer-open-ddr3-util` for the packed resource counts from nextpnr.
This skips placement and routing, so it doesn't check timing.

After `make primer-stock-open-ddr3`, run
`python3 boards/tang_primer_20k/capacity.py` from `rtl/` to see placed
resources and clock margins. Pass a different build directory as the
argument to inspect another route. The report counts LUTs and carry cells
by physical position. A LUT and an ALU with the same index in a tile
share one position. Placement can also add pass-through LUTs and move
flip-flops into I/O cells, so the counts differ from packing.

#### Logic and timing

The 128 MiB XGA build includes the guest power switch, HDMI, USB, SD DMA, the
16 KiB cache and `samo-lib/mbr/flash.rom`. It routed with router1, seed 3
and heap timing weight 25.

| Packed LUT4s of 20,736 | Flip-flops | ALUs | Block RAMs of 46 |
| ---: | ---: | ---: | ---: |
| 14,134 | 5,897 | 2,086 | 32 |

| Clock | Target | Post-route maximum |
| --- | ---: | ---: |
| CPU and pixel | 64.8 MHz | 69.68 MHz |
| DDR3 controller | 97.875 MHz | 122.40 MHz |
| USB | 60 MHz | 100.83 MHz |

Seeds 1 and 2 give 69.57 and 66.04 MHz for the CPU and pixel clock.
router2 finished only with seed 3, at 61.20 MHz.

These are nextpnr estimates for one placement. The longest CPU path
runs from the stack pointer to an internal RAM write enable, with
0.14 ns of setup margin. The serializer uses the 324 MHz PLL output
directly. The timing table covers the logic clocks. It doesn't measure
the HDMI signal at the connector.

After routing, 14,246 LUTs and 2,086 carry cells occupy 16,332 of
20,736 positions (78.8%). The design uses both PLLs and 32 of 46
block RAMs.

These choices make the core small and its paths short:

- The open DDR3 build passes `-nowidelut` to Yosys, so functions map to
  LUT4s. Five- through eight-input LUTs built from several LUT4s and
  dedicated multiplexers take more LUT4 sites and lengthen the CPU
  paths.
- The pipelined core decodes each instruction to one bit per operation
  and one per operand form. `gen_decode.py` emits these masks from the
  same patterns as the binary decoder of the multicycle core, so fetch
  control and immediate selection test single bits. Synthesis drops the
  bits that execute doesn't read.
- PSRSET and PSRCLR decode the five writable PSR bits one by one. A
  variable index into the whole PSR keeps the reserved bits and the
  second stack pointer in the PE netlist.
- Immediate SP adjustments, calls, returns, pushes, pops and exception
  frames share one word adder, and post-increment loads and stores
  write back through the ALU.
- The PE build leaves out the paths of the extended personality, the
  SPI shifts each character past a tap at the last bit, and the boot
  ROM shares a block with the peripheral registers.
- The load-use interlock checks the operand form of the next
  instruction before comparing register numbers. A load that doesn't
  read the loaded register, such as an SP-relative load or a load to the
  same destination, issues without a stall, and the repeated-load
  benchmark takes 12 clocks a pass. On the Linux boot in the board model
  the cache reads about 2% more DDR lines with this interlock, and the
  boot takes 0.17% more clocks to the shell.

The Dock measurements below come from earlier builds of the design at
the same clocks.

#### Board timing and peripherals

A data access through the cache completes from a register one clock
after the tag compare. The core advances its pipeline on the data ready
signal, so a combinational answer put the tag block RAM ahead of most
core state, and the same design without the register routed at 50 to
58 MHz. In the board model, reset to the Linux shell took 386,388,704
clocks with the register and 378,039,094 without it, 2.2% more.

CK, the commands and the addresses leave through OSER4 blocks on the
same PCLK and FCLK as DQ and DQS, so their pin timing is the same in
every placement. Earlier builds made CK in a fabric LUT and registered
the commands in fabric flip-flops. Their timing moved with the routing,
and three of five placements stopped at the first DDR3 access. CK then
passes through an IODELAY of 24 steps. On the Dock the memory test
passes from 0 to 48 steps. Without the IODELAY, the last beats of write
bursts are lost, mostly on the upper byte lane, and from 56 steps the
read calibration doesn't finish. Read calibration ends after 256 clean
training reads in a row. With 8, a sample phase that later returned
wrong data was sometimes chosen. The SoC leaves reset once calibration
ends. The seed 1, 2 and 3 images pass the boot flash memory test (menu
item H) and boot Linux to the shell on the Dock.

The LCD, GPIO, interrupt, clock and SDRAM registers read back from one
block RAM (`SHARED_REG_RAM`). On the Primer, `PACK_BOOT_ROM` places the
boot ROM in words 256–511 of that same block. The register writes and
reset sweep address only words 0–127. A data read of the ROM window
reads words 256–511. An accepted I/O request has priority on the read
port, and a competing ROM fetch is retried. Timer channels 3 and 4,
which Grifo, Linux and NuttX leave unused, are left out
(`TIMER_CHANNELS`).

Leaving out the panel and touch interface also idles the display scan,
the row fetch in the fabric and the row buffer in the cache. That saves
another 1,250 LUT4s, 720 flip-flops and 498 ALUs.

The HDMI output (`dvi_output.sv`) sends 1024×768 with negative sync
pulses. Grifo and classic applications use a centred 720×624 image with
each guest dot drawn as 3×3 pixels. The scanner requests each row three
lines ahead and starts reading dots 1024 clocks after requesting DDR3.
The pointer tip scales from half guest dots to output pixels. The
arrow keeps its original 11×17 shape. OSER10 blocks serialize the TMDS
words and TLVDS_OBUF drives the HDMI pins.

Linux sees the same 1024×768 register signature as on the OneChipBook.
`startx` draws the desktop at full resolution with a 128×48 xterm and
the touch keyboard underneath. Use `WR_X11_CLASSIC=1 startx` for the
tripled panel layout. The console keeps the touch keyboard and scaled
panel when a physical keyboard isn't present. The separate RGB panel
build doesn't advertise the extra mode.

Native scanout reads 128 bytes per line from a 96 KiB monochrome
framebuffer in DDR3. Both modes share the row buffer. See the
[OneChipBook video register](../onechipbook12/README.md) for the address
and bit order. In `rtl`, `make primer-dvi-test` decodes two tripled frames,
including the arrow and sync timing. `make native-video-test` checks
every active pixel of a full-resolution frame with DDR3 stalls. The
earlier 800×600 output was tested on a Dock. XGA still needs a hardware
check.

A USB mouse on the Dock USB port (switch set to host) replaces the touch
panel. `usb_host.sv` is a hardware USB host on the Dock ULPI PHY (vendor
0x0424, product 0x0006). The host switches on VBUS, resets the bus once a
device attaches, enumerates a boot-protocol mouse at full or low speed,
and polls it once a frame. `usb_pointer.sv` turns the mouse reports into
the CTP serial reports of the original touch panel on the guest touch
line, so Grifo, Grifo applications and Linux run unchanged. A mouse count moves the pointer
half a guest dot. The left button touches at the pointer, the right
button holds the history button and the middle button the search button.
The HDMI output draws the pointer as an arrow from the first move. The
host runs on the inverted 60 MHz PHY clock. The PHY clock pin isn't a
global clock input, and on general routing the clock skew broke hold
times, so the inverted clock enters the global network through a BUFG.
The mouse adds 1,618 LUT4s, 374 ALUs, 645 flip-flops, eight RAM16SDP4s
and the BUFG.

`make primer-usb-test` runs the host against a cycle model of the ULPI
PHY and a packet model of a mouse at full and low speed. The model mouse
NAKs, corrupts a packet, loses an ACK, stalls SET_IDLE, and is unplugged
and plugged in again. `make primer-usb-pointer-test` decodes the touch
reports from clicks, drags and a detach. `make primer-usb-bench` builds
a host-only image that prints the host state on the USB serial port at
115200 baud. On the Dock it enumerated a full-speed mouse with a 64-byte
control endpoint and decoded movement and all three buttons. With the
full image, the mouse moved the arrow, typed `uname -a` on the Linux
on-screen keyboard, and in Grifo started the ZIM reader from the launcher
and searched for an article.

The 16-bit timers count at the MCLK that CLKCNTL selects
(`wikireader_timer_tick`): the PLL rate, the 48 MHz OSC3 divided by up
to 32, or OSC1. While idle, Grifo suspends from OSC3 divided by 32 and
sets timer 2 to power off after 120 seconds at that clock. With the timers
at the full clock, Grifo powered off after 3 seconds, and touches had
no effect on the launcher.

The extended personality of the core, which only the KV260 uses, is left out
with `EXTENDED(0)`. It is chosen by an input held in a register loaded at
reset, so synthesis kept it on a constant input.

Yosys's Gowin library gives a block RAM output zero delay, so the mapper
places the cache's tag compare and ready signals deep in the core's
logic. The build marks the core's two ready inputs with `primer_late`, a
3 ns delay box that abc9 keeps through LUT mapping, and replaces the
boxes with wires before cell legalization.
[Delay box](late_lib.v) · [Replacement](late_unmap.v)

The interrupt controller registers its priority winner, so a request
reaches the core one clock after its flag and enable are set. The display
row buffer is an 8 × 32-bit distributed RAM that the cache fills a word
a clock from the returned line. A distributed RAM cell occupies a whole
logic tile for 16 × 4 bits, so shallower buffers stay in flip-flops. The timing report
doesn't measure the forwarded clock or read-strobe margin at the DDR pins.

The RAM size test checks the controller register, instruction fetch and
data access at the end of each 16 MiB region, the first address beyond
RAM and the native framebuffer register for both memory sizes. The HDMI
test places the last row at the end of 128 MiB. The open DDR3 memory
test exercises 512 bursts across the 128 MiB address space and
checks row, bank, column, byte enables and refresh under load. A separate
pin-level test runs the actual PHY and the upstream SERDES simulation
models against an x16 burst responder. It checks reset timing, the four
mode-register writes, ZQ calibration, and the write preamble and postamble.
These checks caught two PHY faults. The write strobe toggled a clock early,
and the read calibration could adjust phase within a clock but miss an
early strobe in the preceding clock. The Dock patch gates the write
strobe with write-data enable and uses the high calibration bit to select
the earlier read window. The test trains and reads back each byte lane at
modeled read-strobe delays of 2, 6 and 9 ns. The full WikiReader simulation
models RAM at the controller/PHY boundary so it can boot and run the guest.
It reads the simulated SD card through the board's SPI interface. On the
Paris fixture, the keyboard, search results and article photo matched the
emulator reference. The pin-level test models IODELAY as a wire, so the
first write strobe edge arrives 6.000 clocks after WRITE, against 6.249
with the fabric CK. The CK delay comes from the board sweep above.

#### DDR3 bench test on the Dock

`make primer-ddr3-bench` builds `build/primer-ddr3-bench/ddr3-bench.fs`
from the same memory PLL, controller, PHY and pin settings as the full
image, with a test pattern generator in place of the CPU. Run it on the
Dock before the full image to check DDR3 calibration and read capture on
the board, with the serial console open at 57600 baud, 8N1.

```sh
openFPGALoader -b tangprimer20k -m build/primer-ddr3-bench/ddr3-bench.fs
```

Each pass writes every 16-byte line of the 128 MiB guest window with
pseudo-random data, inverts a random set of bytes in each line with a
masked write, then reads every line back. A pass spans many 64 ms
refresh intervals. A successful run prints these lines.

```text
DDR3 bench: memory PLL locked
DDR3 bench: calibrated
pass 00000000 errors 00000000 dq 0000 first 000000 xor 00000000000000000000000000000000
```

`errors` counts the lines that read back wrong. `dq` has bit i set for a
failure on DQ line i, `first` is the first wrong line and `xor` the
difference read there. A blank console means the memory PLL is not
locked. `waiting for calibration` repeats once a second while read
training is incomplete. `stall at line L phase P` appears when a
write (phase 1), masked write (2) or read (3) is still unfinished after a
second. LED 0 changes state after each pass and
LED 1 stays lit after the first error. S0 restarts the test.
`make primer-ddr3-bench-test` checks the patterns, the report, an
injected DQ fault and a stalled read in simulation. The earlier 32 MiB
bench ran 2,920 passes on the Dock without an error. The 128 MiB bench
still needs a hardware check.

#### Block RAM test on the Dock

`make primer-bram-test` builds `build/primer-bram-test/bram-test.fs`. It
reads the 64 KiB boot flash image through the page map and payload ROM of
the WikiReader build, from the 27 MHz pin clock, and prints a Fletcher-16
checksum for each 256-byte page at 57600 baud. LED 0 lights when the dump
is complete. Compare a capture of the serial output with the flash image:

```sh
python3 boards/tang_primer_20k/bram_check.py "$FLASH" serial.log
```

On the Dock, all 256 pages matched with both the GW2A-18 and GW2A-18C families.

#### L1 cache decision

The 60 MHz Dock build keeps the shared **16 KiB L1**. It leaves 14 block
RAMs free. Doubling the cache takes eight more blocks for data and one
for tags, leaving five. Both sizes use 16-byte lines with the same hit
latency.

Measured at `b2c1b597`, both sizes met timing with seed 3, and the
32 KiB cache reached the Linux shell prompt 3.1% sooner, 196 ms at
60 MHz. With the boot ROM in the register block, the 32 KiB
configuration packs into 41 block RAMs.

| L1 | Block RAMs | Post-route CPU | Clocks to shell |
| --- | ---: | ---: | ---: |
| 16 KiB | 33 | 70.20 MHz | 384,574,090 |
| 32 KiB | 42 | 67.63 MHz | 372,805,755 |

The following measurements use an earlier core and memory controller.

| L1 at the 60 MHz target | Whole-design block RAMs used / free | Best post-route CPU timing |
| --- | ---: | ---: |
| 16 KiB | 30 / 16 | 62.07 MHz |
| 32 KiB | 39 / 7 | 59.02 MHz across seven placements |
| 32 KiB with experimental 2,048 × 8 RAM banks | 39 / 7 | 59.47 MHz across three placements |

The 60 MHz stock firmware simulation used the same boot flash, Paris card
and touch script to compare the two L1 sizes. The keyboard and photo
times end when the guest framebuffer first matches the emulator, sampled
every millisecond.

| Interaction | 16 KiB L1 | 32 KiB L1 |
| --- | ---: | ---: |
| Reset to keyboard | 907 ms | 904 ms |
| Tap to Paris article photo | 1,641 ms | 1,622 ms |

The photo matched byte for byte at both sizes. From the tap through the
matching panel scan, DDR line reads fell from 376,874 to 322,509. Both
runs fetched the same 510 SD blocks. Doubling the L1 saved 19 ms (1.2%)
from the tap to the matching photo.

Use the search framebuffer only to check correctness. Its repaint waits
for the 200 ms keyboard bubble and the idle loop's 20 ms poll. Use the
article render and Linux workloads for performance comparisons.

On the same Linux self-test card, reset to the BusyBox shell took
539,280,854 clocks with 16 KiB and 510,779,924 with 32 KiB (8.99 s and
8.51 s at 60 MHz). The larger L1 cut elapsed time by 5.3% and DDR line
reads by 20.8%, from 6,662,139 to 5,274,255. Both runs passed the kernel,
BusyBox and SD write checks before reaching the shell.

The cache stress test passed at both sizes with 200,000 randomized data
requests alongside instruction fetches and display reads. It stops issuing
requests and drains the write-combining buffer before comparing the final
DDR contents to its byte model. From `rtl/`, run `make primer-ddr3-test`
and `make primer-ddr3-test PRIMER_CACHE_INDEX_BITS=11`.
[Route results and workload counters](results/open-ddr3.txt)

#### Linux and X11 on the 16 KiB build

The 60 MHz / 97.875 MHz configuration booted C33 Linux 7.4-rc5
from Grifo, mounted its ext4 root over simulated SD and reached the
BusyBox serial shell in 354,538,405 CPU clocks (5.91 s at 60 MHz).
With `wr.selftest` enabled, it passed the process, signal, ptrace, libc,
DRM, BusyBox and SD write checks. It reached the shell after 539,280,854
clocks with those checks enabled.
The Linux application and card runtime tests also passed, including the
C33 syscall ABI, signal delivery, native ELF TLS, dynamic and static
pthreads, 64-bit atomics, cross-process IPC, C++ and strace. The runtime
run completed after 1,424,248,588 CPU clocks and 15,552,495 DDR line reads.

The X11 regression displayed twm, xterm and a 64×48 xeyes window. Taps
on the simulated GT911 typed `touch /k` into xterm via xvkbd. The two
xeyes image hashes, `0bbe3e1a` before the taps and `0d08d933` after,
matched the reference emulator at both positions. The panel capture
differed from the reference in 4 of 49,920 pixels. The RTL run reached
`XEYES PASS` after 2,820,795,085 CPU clocks and 49,352,001 DDR line reads.
[Recorded test output and image hashes](results/open-ddr3.txt)

![240 × 208 panel capture from the open-DDR simulation after the touchscreen test](results/xeyes.png)

To repeat the Linux runs, use a fresh FAT card image with `kernel.elf`
(Grifo), `init.app`, `linux.app`, `linux.ico` and the ext4 `linux.img`.
For the boot checks, put `linux.ico : linux.app loglevel=7 wr.selftest wr.blank=0`
in `init.ini`. For X11, omit `wr.selftest` and include `xpty.bin`,
`xwin.bin`, `xtest.sh` and `xrun.sh` from the X11 fixture. In the
fresh fixture's `xrun.sh`, add `echo RTL_TOUCH_READY` immediately after the
first `xwin.bin --eyes` capture writes `xeyes0.txt`. This starts the taps
after the baseline image exists. Set `SELFTEST_CARD` and `X11_CARD` to
the resulting image paths. The simulator keeps guest writes in memory.
[Linux fixture builder](../../../linux/app-test.py) · [X11 fixture builder and UI test](../../../linux/x11/run.py)

```sh
# From rtl/, with the boot flash and tool paths set as above
sim=build/primer-open-ddr3/test
make "$sim" build/primer-stock/boot.hex build/primer-stock/ram.hex
"$sim" --run 4500000000 --until 'C33 BusyBox shell ready on ttyEP0' \
    "$SELFTEST_CARD" build/primer-open-ddr3/linux-selftest.pgm
"$sim" --run 16000000000 --until 'XEYES PASS' \
    --type-after 'C33 BusyBox shell ready on ttyEP0' --type 'sh /mnt/sd/xrun.sh
' --taps-after RTL_TOUCH_READY --tap-spacing-ms 400 \
    --taps '108,131 204,131 156,131 84,175 132,153 84,197 36,197 36,153 36,197 180,153 204,197' \
    "$X11_CARD" build/primer-open-ddr3/linux-xeyes.pgm
```

The literal newline in `--type` submits the command to the guest shell.
For the runtime suite, the card also carries the programs in
`linux/card/tests.list`. From the serial shell we ran the application
checks in `linux/app-test.py`, then the card's `t` script and read back
its `thread.txt`. [Card runtime tests](../../../linux/card/bin/t)

To try an image on the Dock, use its JTAG port and load SRAM with
`openFPGALoader -b tangprimer20k -m build/primer-open-ddr3/wikireader.fs`.
Use the serial console, S0 reset, panel and SD card setup described for
the vendor build above.

**Building the FPGA tools from source.** The tested OSS CAD Suite release
is 2026-12-28. Its synthesis and routing revisions are Yosys
`af1f8ac0d64f77b60b09d7a601bcbd9be7da8296` and nextpnr
`1d2a49346db65bf8dbf1214d7a60606c9fd3c002`. Yosys pins its ABC
submodule at `87a6f1a1462d9aea58216913bf98e21c67b91949`.
With those revisions checked out, initialize Yosys's submodules and build
with CMake. The board uses the built-in Verilog frontend. On macOS use
upstream Flex 2.6.4 for the lexer and its C++ header. Pass
`-DFLEX_EXECUTABLE="$FLEX_PREFIX/bin/flex" -DFLEX_LEXER_INCLUDE_DIR="$FLEX_PREFIX/include"`
to Yosys's CMake configuration. For nextpnr,
install Eigen3 and Boost, and point `APYCULA_INSTALL_PREFIX` at a Python
environment containing Apicula's dependencies. Keep `PYTHONPATH` pointing
at the patched checkout containing the GW2A-18 and GW2A-18C databases.

```sh
git -C "$YOSYS_SRC" submodule update --init --recursive
cmake -S "$YOSYS_SRC" -B build/native-yosys -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PWD/build/open-tools" \
  -DYOSYS_USE_BUNDLED_LIBS=ON -DYOSYS_WITHOUT_SLANG=ON -DYOSYS_ENABLE_UNIT_TESTS=OFF
cmake --build build/native-yosys && cmake --install build/native-yosys

cmake -S "$NEXTPNR_SRC" -B build/native-nextpnr -G Ninja \
  -DCMAKE_INSTALL_PREFIX="$PWD/build/open-tools" -DARCH=himbaechel \
  -DHIMBAECHEL_UARCH=gowin -DHIMBAECHEL_GOWIN_DEVICES='GW2A-18;GW2A-18C' \
  -DBUILD_PYTHON=OFF -DUSE_IPO=OFF -DAPYCULA_INSTALL_PREFIX="$VIRTUAL_ENV"
cmake --build build/native-nextpnr && cmake --install build/native-nextpnr
export PATH="$PWD/build/open-tools/bin:$PATH"
export APICULA_PYTHON="$VIRTUAL_ENV/bin/python"
export GOWIN_PACK="$APICULA_PYTHON -m apycula.gowin_pack"
```

The chip database of nextpnr has a format number, 9 in this revision, and
nextpnr loads only a database with that number. Move the suite, the
Apicula checkout and `apicula-sstl15.patch` together. The Apicula revision
is the one in the suite.
[Yosys source](https://github.com/YosysHQ/yosys/tree/af1f8ac0d64f77b60b09d7a601bcbd9be7da8296)
and [nextpnr source](https://github.com/YosysHQ/nextpnr/tree/1d2a49346db65bf8dbf1214d7a60606c9fd3c002).

### nextpnr on the C33

The place-and-route step also runs on a C33: `nextpnr-c33.sh` builds the
pinned nextpnr as one static program for Linux on the extended core of
the [KV260](../../../kv260/README.md). Yosys and the Gowin packer still
run on the host. The script runs in the `wr-linux` VM and uses the
toolchain of `linux/toolchain-gnu.sh`. The netlist and the chip database
of the OSS CAD Suite are read unchanged. The script pins nextpnr
`2b232794`, which loads database format 7: use the 2026-12-04 suite,
extracted to `$SUITE`, for this build.

```sh
# In the build VM, from rtl/.
boards/tang_primer_20k/nextpnr-c33.sh --native
W=$HOME/wr-linux/nextpnr-c33 Q=$HOME/wr-linux/qemu-c33-work
B=build/primer-ddr3-bench
$Q/qemu-11.2.0/build/qemu-c33 $W/nextpnr-c33 \
	--device GW2A-LV18PG256C8/I7 --vopt family=GW2A-18C \
	--vopt cst=$B/pins.cst --sdc boards/tang_primer_20k/ddr3_bench.sdc \
	--json $B/synth.json --router router1 --seed 3 \
	--placer-heap-timingweight 25 --write c33.json \
	--chipdb $SUITE/share/nextpnr/himbaechel/gowin/chipdb-GW2A-18C.bin
```

For `primer-ddr3-bench` the routed JSON is byte-identical to the one from
`nextpnr-native`, the same source built with GCC for the VM without fused
multiply-add. The macOS suite gives a different routing of the same
netlist. That build has another compiler and C++ library.

| `primer-ddr3-bench`, seed 3, nextpnr `2b232794` | |
| --- | ---: |
| C33 units, place and route | 970.4 billion |
| Floating-point operations | 3.0 billion |
| Units added by the former software doubles, estimated | 499 billion |
| Units, packing only | 1.58 billion |
| Clocks per unit, packing, `wremu-kv260` with core time | 1.42 |
| OSS CAD Suite on an Apple M2 | 39 s |

A unit is an instruction with the prefixes and the delay slot. The
software estimate multiplies each operation count by the measured length
of the libgcc routine: 117 units for an addition, 246 for a
multiplication and 807 for a division. At the clocks per unit of the
packing step, one 160 MHz core takes 2.4 hours for the design. Routing
follows more pointers than packing, so that figure is a lower estimate.
The complete Primer image takes about eight times as long as this design
on the M2.

`qemu-c33` with the [profile plugin](../../../host-tools/qemu-c33/README.md#profiles)
puts 45% of the units in four functions of the Gowin code:

| Function | Units |
| --- | ---: |
| `GowinImpl::checkPipAvail` | 15.5% |
| `GowinUtils::find_connected_bels` | 12.4% |
| `GowinUtils::is_global_pip` | 9.9% |
| `chip_tile_info` | 7.2% |

They look up wire names and tile data in integer code. Floating-point
instructions are 0.3% of the total.

### Standalone open DDR3 toolchain experiments

The [DLL-off DDR3 controller](https://github.com/psuggate/misc-verilog-cores/tree/de7e454a00e9e4a1b3c1a36abd75f550c6450fed/synth/gowin-ddr3-test)
produces a standalone USB-to-DDR3 test image using Yosys, nextpnr and
patched Apicula. It uses ordinary OSER4/IDES4 blocks for the 16 data lines
and two strobes. We selected the upstream 97.875 MHz memory clock setting,
with a 195.75 MHz serializer clock from the 27 MHz oscillator. nextpnr met
the memory-domain and 60 MHz USB constraints. It routed part of the memory
clock on general fabric. The reports don't establish DDR pin timing or the
sampling margin at the RAM chip.

The local packer patch selects the internal reference in the DDR banks,
accepts the 1.5 V LVCMOS button inputs there, and turns off the pull-ups of
the differential strobes. We compared the packed BANK settings and all 47 DDR
pads' IOB configuration bits to an independent Gowin 1.9.11.03 build of
the same PHY. The checks matched, including both pins of each strobe. These
checks don't cover every routing or IOLOGIC bit. Board calibration and USB
write/readback still need verification.

**DDR3-800 controller.** The [Apache-2.0 controller](https://github.com/nand2mario/ddr3-tang-primer-20k/tree/a6d866d2369eb27e99cedee6c0cb8a09f311fa57)
builds for this board without the encrypted DDR3 controller. Gowin Education
1.9.11.03 produced a standalone memory-test bitstream using 1,357 of
20,736 logic units. Its timing report lists 101.323 MHz for the 100 MHz
controller clock. We haven't run this image on a board. The full open build above uses the DLL-off controller. The DDR3-800
core exposes a 16-bit write port and a refresh request.

With OSS CAD Suite 2026-12-04, Yosys synthesized the same test including
one DLL, two DQS blocks, 16 input deserializers and 20 memory output
serializers. nextpnr `2b232794` stopped at DQS placement. The current
device description needs the physical sites, their dedicated connections
to the serializers, and support for programming them.

**DDR input voltage.** Stock Apicula `2b32dffb` leaves out the bank's I50
reference setting. The [packer patch](apicula-sstl15.patch) enables
it for the Primer's data banks 4 and 5 and the SSTL15 control outputs
in bank 6, with explicit `BANK_VCCIO=1.5` and
single-ended `SSTL15` using the internal reference. It also honors the
1.5 V setting on input-only DDR banks and retains the LVCMOS15 input
settings for the Dock buttons in mixed banks. We compared the bits covered by the
database's BANK table against Gowin on DQ0 and DQ15 together, then on all
16 DQ pins, each as inputs, outputs and bidirectional pins. Both banks
matched in all six designs. The vendor also selects I50 on output-only
SSTL15 banks. Comparisons with LVCMOS15 keep I50 clear.

**Strobe and delay blocks.** Starting with the routed open controller, we
changed one primitive parameter per build. Each of five builds changed
exactly one bit in the decoded configuration array. Coordinates below are
zero-based (row, column) in Apicula's tile grid and within the tile.

| Parameter changed | Primer pins or setting | Tile | Bit |
| --- | --- | --- | --- |
| DQS0 `HWL` | G2/G3, DQ[7:0] | (54, 10) | (27, 42) |
| DQS1 `HWL` | J5/K6, DQ[15:8] | (54, 45) | (27, 42) |
| DLL `CODESCAL[0]` | 101 → 100 | (54, 55) | (2, 67) |
| DLL `CODESCAL[1]` | 101 → 111 | (54, 55) | (1, 67) |
| DLL `CODESCAL[2]` | 101 → 001 | (54, 55) | (0, 67) |

Both strobe tiles are type 73. Their HWL bit is already in Apicula's
`longfuses[73]['unknown_58'][(29,)]`. These measurements locate configuration
bits. Routing and hardware calibration still need verification.

To reproduce from `rtl/`, put OSS CAD Suite's binaries on `PATH`.

```sh
git clone https://github.com/nand2mario/ddr3-tang-primer-20k build/open-ddr3-controller
git -C build/open-ddr3-controller checkout --detach a6d866d2369eb27e99cedee6c0cb8a09f311fa57
boards/tang_primer_20k/test-open-ddr3.sh controller build/open-ddr3-controller
```

The controller probe currently stops at DQS placement. With the patched
Apicula checkout and device database prepared above, run the VREF probe.

```sh
PYTHONPATH="$PWD/build/open-ddr3-apicula" boards/tang_primer_20k/test-open-ddr3.sh vref
```

To build the DLL-off USB demo, use the same patched Apicula checkout. The
probe extracts the pinned controller sources into its build directory and
applies the Dock patch there.

```sh
PYTHONPATH="$PWD/build/open-ddr3-apicula" boards/tang_primer_20k/test-open-ddr3.sh lite build/ddr3-lite-src
```

The output is `build/open-ddr3-test/lite/probe.fs`. The probe checks the
actual PLL dividers, all three DDR bank settings, and the configuration bits for the
47 DDR pads in the packed file. To try it on the Dock, load it into SRAM with the following command.

```sh
openFPGALoader -b tangprimer20k -m build/open-ddr3-test/lite/probe.fs
```

S0 resets this experiment. L16 indicates memory configuration and N16
indicates USB configuration (both active low). Select USB device mode on
the Dock and connect its user USB-C port to the host for the data test.
[Sipeed Dock USB interfaces](https://wiki.sipeed.com/hardware/en/tang/tang-primer-20k/primer-20k.html)

The upstream Rust driver can write its
32-byte pattern and read it back over USB. Check the returned payload against
the pattern in each run. The driver logs the bytes and its exit status
alone doesn't verify a match. [Driver source](https://github.com/psuggate/misc-verilog-cores/blob/de7e454a00e9e4a1b3c1a36abd75f550c6450fed/driver/src/main.rs)

```sh
cargo run --manifest-path build/ddr3-lite-src/driver/Cargo.toml -- --sdram --chunks 1 -v
cargo run --manifest-path build/ddr3-lite-src/driver/Cargo.toml -- --sdram --chunks 1 -v --invert
```

The VREF probe decodes the packed image and checks both banks against the
vendor reference. To regenerate the five single-bit comparisons, supply
the absolute path to the installed Gowin shell. The script writes the
baseline and five variants under `build/open-ddr3-test/reference/`.

```sh
GW_SH="$PWD/build/gowin-runtime/gw_sh" boards/tang_primer_20k/test-open-ddr3.sh reference build/open-ddr3-controller
```

### Memory system

Guest RAM at `0x10000000` sits behind a shared, direct-mapped
cache. The default 16 KiB cache holds 1,024 lines. Setting
`PRIMER_CACHE_INDEX_BITS=11` doubles that to 2,048 lines (32 KiB). Each
line holds 16 bytes and takes one DDR3 burst to fill. The
1 Gbit x16 device has 13 row bits. The application port skips bit 23
(the extra row bit) and places the high three line bits in bits 26:24.
The open controller removes that gap and interleaves the eight physical
banks between the column and row fields. The vendor build uses only
the low 32 MiB.

- The fetch port and the data port read the cache through separate block
  RAM ports and share every line. A hit answers in the cycle after the
  request on either port.
- A store updates a cached line and goes to DDR3 through a write-combining
  buffer, so consecutive stores to one line cost one burst. A store miss
  leaves the cache unchanged.
- After a fill for the fetch port, the following line is read ahead into a
  one-line buffer, and a fetch miss on that line is filled from the buffer.
  A store to the same line cancels the read ahead, including when the
  store enters the write buffer on the cycle the read launches.
- A line displaced by a fill for the data port stays readable by the fetch
  port in a one-line buffer, so a loop and its data can share an index.
- Requests and bursts cross between the CPU and application clocks through
  a toggle handshake.

The internal RAM areas are block RAM with one port for fetch and video and
one for data, so a load or store there takes one cycle beside the fetch.
Peripheral registers answer in three cycles. The SD DMA engine shares the
data port and has priority over the CPU.

Port B of every block RAM runs in read-before-write mode. In normal mode,
on the board, a store to internal RAM corrupted bits of the word that the
data port read last ([yosys issue 6365](https://github.com/YosysHQ/yosys/issues/6365)):
a Linux self-test found 83 bad words in 2 KiB and 20 bad SD CRC table
entries, and the kernel panicked in internal-RAM code. The same placement
and routing at 48 MHz gave the same errors, and repacked in
read-before-write mode it gave none. The Verilator model returns the old
contents on a write to match, and boots Linux in the same cycle count.
Gowin EDA stops with error PA2122 on that mode for DPB, so its builds keep
normal mode.

Run `make -C rtl primer-ddr3-test` to check the simultaneous store and
read ahead. The test then drives both cache ports with 200,000
random loads and stores and concurrent fetches over lines that displace
each other, against a byte model, with stalled DDR3 commands and varying
read latency. Add `PRIMER_CACHE_INDEX_BITS=11` to run the same test
across both halves of the 32 KiB cache.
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

### Ethernet

`make PRIMER_ETHERNET=1 primer-stock-open-ddr3` adds an Ethernet MAC for
the RTL8201F of the Dock to the open DDR3 image and writes it to
`build/primer-open-ddr3-ethernet/wikireader.fs`. The MAC
([`wikireader_ethernet.sv`](../../wikireader_ethernet.sv)) has the register
layout of the OpenCores 10/100 MAC, so the `ethoc` driver of Linux runs it
unchanged, with phylib and the Realtek PHY driver on the MDIO bus:

| | |
|---|---|
| Registers | `0x302000`, 2 KiB: mode, interrupt source and mask, MDIO, station address, multicast hash, then the descriptors at `0x302400` |
| Packet buffers | `0x304000`: two transmit and five receive buffers of 1,536 bytes in six block RAMs |
| Interrupt | port input 1, vector 17 |
| Board-features word | `0x301AF8`, a reserved word of the LCD controller, reads `0x57460001`: the tag `0x5746` and bit 0 for the MAC. The kernel enables the device-tree node from it |
| Link | RMII at 100 Mbit/s, full duplex, on the 50 MHz reference clock from the PHY |

The pins are those of the pin table in the Sipeed examples
(`ethernet.cst`): the PHY drives
the reference clock on A9, which reaches the global clock network through
a LUT and a BUFG. MDC and MDIO are F14 and F16, the I2C bus of the camera
and touch connectors, so this image is without the GT911 pins, which the
HDMI image leaves unused. The PHY reset is F10, the pin that `usb.cst`
holds high for the USB PHY. RX_ER is left unconnected: a frame with a
symbol error fails the CRC check.

`make -C rtl ethernet-test` runs the MAC alone against a model of the PHY
and of the driver sequences, on rings of 2 + 5 and 4 + 8 buffers. For the
whole path, build the simulation with `make PRIMER_ETHERNET=1
build/primer-open-ddr3-ethernet/test`: its PHY model answers on MDIO at
address 1 and carries RMII frames to the user-mode network of wremu
(`10.0.2.2` is the host). With a Grifo card that holds the kernel and root
image of `make -C linux build`, Linux took a DHCP lease, pinged the host
in 2.4 to 3.8 ms and fetched a 64 KiB file intact over HTTP, 42 frames out
and 59 in with good CRCs, in 656,221,944 CPU clocks from reset:

```sh
build/primer-open-ddr3-ethernet/test --run 3000000000 --until NET1DONE \
    --type-after 'C33 BusyBox shell ready on ttyEP0' \
    --type 'until ip addr show eth0 | grep -q "inet 10"; do sleep 1; done; ping -c 2 10.0.2.2; wget -q -O /tmp/b http://10.0.2.2:18080/blob.bin; md5sum /tmp/b; echo NET$((1))DONE
' "$CARD" build/primer-open-ddr3-ethernet/network.pgm
```

On the same model an SSH login from the guest (`dbclient` with
mlkem768x25519-sha256 and Ed25519 keys, a command through an `sshd` on the
host) takes 0.84 s and one with curve25519-sha256 0.69 s; the SDRAM timing
of the WikiReader in wremu gives 2.9 s and 2.2 s. An X25519 operation of
Monocypher takes 0.067 s here against 0.22 s there. A server on the host
has to wait for the simulation: `sshd` needs `LoginGraceTime 0`.

The image also has the Dillo web browser for the 1024×768 output:
`startx dillo URL`, or the Dillo entry in the root menu of the desktop.
`linux/README.md` has the changes that Dillo and FLTK took for a display of
one bit a pixel without an MMU, and the page load times in wremu
(`make -C linux browser-test`).

With the MAC the image packs 15,455 LUT4s, 6,600 flip-flops, 2,298 ALUs and
38 of 46 block RAMs (1,321 LUT4s, 703 flip-flops, 212 ALUs and 6 block
RAMs more). It routed on seeds 1, 2 and 3 with router1 and heap timing
weight 25:

| Seed | CPU and pixel clock, 64.8 MHz | DDR3, 97.875 MHz | RMII, 50 MHz |
| ---: | ---: | ---: | ---: |
| 1 | 72.09 MHz | 117.45 MHz | 93.12 MHz |
| 2 | 71.86 MHz | 117.19 MHz | 92.19 MHz |
| 3 | 69.15 MHz | 129.94 MHz | 102.54 MHz |

The six buffer memories map to `SDPX9B` cells, the block RAM form without
the read fault of a GW2A dual-port block whose write port also reads.
wremu has the same MAC with `WREMU_ETHERNET=1` (`emulator/README.md`), and
`make -C linux net-test` runs the network checks there.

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
| Tap to matching article frame with photo | 3,262 ms | 1,568 ms | 1,622 ms |

Both columns sample the guest frame buffer every millisecond and report
the first match. The Primer's final frame is byte-identical to the
reference photo frame, and the run read 525 SD blocks from the tap. The
last column triples the modeled DDR3 read latency.

| Interval | Cycles | Retired | DDR3 fetch wait | DDR3 data wait | Local wait | Sleep | Other | SD SPI active |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Boot to keyboard | 54,054,016 | 77.0% | 0.3% | 0.5% | 5.7% | 0.0% | 16.4% | 42.0% |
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

| Article | Result row | Tap to first article screen, original model | Primer |
| --- | ---: | ---: | ---: |
| Apple | 2 | 872 ms | 271 ms |
| Earth | 2 | 1,079 ms | 316 ms |
| Alan Turing | 1 | 821 ms | 252 ms |
| Quokka | 1 | 401 ms | 166 ms |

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
| `load` | External RAM | 12.00 | 23.10 | 192.5% |
| `load` | Internal RAM | 12.00 | 28.35 | 236.3% |
| `store` | External RAM | 12.00 | 35.70 | 297.5% |
| `store` | Internal RAM | 12.00 | 45.15 | 376.3% |
| `long` | External RAM | 68.00 | 181.50 | 266.9% |
| `long` | Internal RAM | 68.00 | 106.50 | 156.6% |
| `ext2` | External RAM | 28.00 | 84.15 | 300.5% |
| `ext2` | Internal RAM | 28.00 | 49.50 | 176.8% |
| `loadseq` | External RAM | 25.34 | 40.05 | 158.1% |
| `storeseq` | External RAM | 12.00 | 23.75 | 197.9% |
| `loadseq8` | External RAM | 38.44 | 75.53 | 196.5% |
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

- **Clocking.** Both PLLs are in use. One supplies the HDMI serializers,
  pixel divider and CPU. The other clocks DDR3 and the DDR3 application port.
- **Block RAM.** The 16 KiB open DDR3 build uses 12 blocks for internal RAM,
  nine for the cache, nine for the OpenWikiReader flash, one for the HDMI
  line buffer and one for the boot ROM and peripheral registers. Flash
  usage depends on the dump.
- **Boot.** The SD card's SPI engine shifts during 42% of the boot
  interval, and the stock loader reads the card through programmed I/O.
- **Branches.** Conditional forward branches are predicted not taken and
  backward ones taken. The `Execute` profile lines report the cycles lost
  to redirects.

Run `test test-random test-compiled primer-display-test primer-runtime-test
primer-touch-test primer-ddr3-test primer-sd-dma-test primer-perf` before
workload comparisons, and compare boot and photo latency on the
full-board simulator after any change that routes. Keep route runs and
full-board sims to two concurrent jobs at most.
