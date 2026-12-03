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
and all 130,560 active RGB pixels in simulation. The placed and routed
build meets the 27 MHz board clock.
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
emulator at the stock search keyboard and after typing `apple` through
the modeled GT911 panel on the I²C pins. The final frame is
`rtl/build/primer-stock/ui.pgm`.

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

The routed V7 build with Gowin EDA 1.9.10.03 meets the 27 MHz CPU clock
and the 99.562 MHz DDR3 application clock. Its timing report gives maximum
frequencies of 28.461 MHz and 109.429 MHz respectively, with zero setup or
hold violations.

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
across the CPU and DDR3 clocks. Run `make -C rtl primer-ddr3-test` to check
bank separation, byte masks, delayed calibration, and stalled commands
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
High-speed DMA is needed for newer builds that enable it.
