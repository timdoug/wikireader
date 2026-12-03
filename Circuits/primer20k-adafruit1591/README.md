# WikiReader carrier for Tang Primer 20K and Adafruit #1591

Open [`primer20k-adafruit1591.kicad_pro`](primer20k-adafruit1591.kicad_pro)
in KiCad 10. The project contains the
schematic, four-layer carrier layout, socket footprint, and the Sipeed module's
STEP model. The board measures 106 × 74 mm and has four M2 mounting holes.
The electrical assignments were checked against the SOM-3961 schematic. The
STEP file is Sipeed’s module model for revision 3690.

The Primer module supplies the FPGA, oscillator, DDR3, configuration flash,
microSD slot, JTAG/UART connector, and 3.3 V rail. J1 provides its power and
connects the display, touch, and buttons to the module. J2 takes the #1591's
40-contact, 0.5 mm flex. A TSC2007 on the carrier reads the four analog touch
contacts on the same flex. The TPS61165 supplies the LCD backlight at about
19 mA. USB-C supplies 5 V through a TPS22918 with controlled startup. Use a
5 V USB-C supply rated for at least 1.5 A.

## Parts that determine fit

| Reference | Part |
| --- | --- |
| J1 | CONCRAFT 0705F0BE40F, the 204-contact socket in Sipeed's reference footprint. Sipeed lists supplier code C367004. |
| J2 | Hirose FH12-40S-0.5SH(55), bottom contact, 0.5 mm pitch, 0.3 mm flex. |
| J3 | GCT USB4125-GF-A, six-contact USB-C power receptacle. |
| U1, U2, U3 | TPS22918DBVR, TSC2007IPWR, and TPS61165DBVR, respectively. |
| L1, D1, C8 | Bourns SRN4018-100M, MBR0540T1G, and 1 µF 50 V X7R. |
| SW1–SW4 | C&K KMR2 normally open top-actuated tactile switches, such as KMR231NG LFS. |

## Mechanical stack

The intended stack puts the 105.5 × 67.2 mm LCD above the carrier, with
spacers clearing the Primer module and components. The LCD flex exits near
the lower left and loops back into J2, a horizontal latch on the component
side of the board. The panel drawing puts the free end of the flex about
46 mm below the glass. The current latch sits near the lower edge of the
carrier, so the panel and board need a fit check to see where the slack can
lie. Moving J2 farther inboard could make that stack thinner.

The KiCad 3D view includes the Primer module. The panel, its flex, the case,
and a battery assembly still need mechanical design.

## FPGA connections

The board uses the existing RGB565 signals for the upper bits of the panel's RGB
inputs and ties the unused lower bits low. The module's microSD and JTAG/UART
use their existing connections. Leave the programmer's 5 V supply disconnected
when USB-C is powering the carrier.

| Function | FPGA pin | SO-DIMM contact |
| --- | --- | --- |
| Pixel clock, HSYNC, VSYNC, DE | R9, A15, D14, E15 | 183, 107, 103, 101 |
| LCD DISP, backlight enable | A12, E10 | 123, 186 |
| TSC2007 SDA, SCL, PENIRQ | F14, F16, C11 | 95, 97, 125 |
| Reset, Random, Search, History | T10, T3, T2, D7 | 15, 165, 163, 159 |

The TSC2007 uses address `0x48` with both address pins tied low. PENIRQ is an
active-low input to the FPGA. Buttons are active low. The three WikiReader
buttons use the module's 1.5 V FPGA bank and the internal pull-ups from the
current constraints.

The carrier needs its own bitstream. Use the panel's 9 MHz pixel clock and the
published 525 clocks per line and 288 lines per frame. The typical horizontal
blanking is 40 clocks from the falling sync edge to active data and 5 clocks
after active data. The corresponding vertical intervals are 8 lines each.
Drive DISP separately from backlight enable for the panel's power sequence.
Read the TSC2007 and calibrate its coordinates before passing them to the
existing WikiReader touch protocol. The current Dock bitstream uses those
control pins for the GT911 and the reference LCD timing.

## Verification

KiCad 10.0.8 reports zero ERC violations, zero DRC violations, zero unrouted
connections, and zero schematic-to-layout differences. The four copper
layers and plated and non-plated drill files export successfully. The board
hasn't been fabricated or powered up. The exact socket availability, LCD
flex fit, and carrier bitstream still need verification.

## Next steps

1. Boot the existing DDR3 bitstream on the Dock with a WikiReader microSD
   card. Use the [Dock programming guide](../../rtl/boards/tang_primer_20k/README.md#build-with-onboard-ddr3)
   to load it into SRAM and capture the serial messages `load: kernel.elf`
   and `EXEC: 268437504`. This can be checked before connecting a display.
2. Fit the actual #1591 and Primer module together. Confirm the flex's
   contact side, pin 1, bend clearance, and access to microSD, JTAG, and the
   buttons. Source J1 against the exact footprint before ordering. Sockets
   with the same contact count can have different mounting holes and heights.
3. Add a separate FPGA build for this carrier. Reuse the C33, DDR3, and
   stock boot path. Add the #1591 raster and display-enable sequencing, then
   read touch through the TSC2007 at `0x48`. Map calibrated points inside
   the centered 240×208 image to the original touch UART protocol and test
   that a tap and release reach the guest. Keep the current Dock regression
   as a baseline.
4. Bring up a carrier prototype from a current-limited 5 V source. Check
   the module and display supplies, the backlight current, and the picture.
   Boot the original firmware, tap `apple` on its search keyboard, and
   confirm that the search results appear.

## References

- [Sipeed module datasheet and hardware downloads](https://wiki.sipeed.com/hardware/en/tang/tang-primer-20k/primer-20k.html#hardware-information)
- [Sipeed reference FPGA pin assignments](https://github.com/sipeed/TangPrimer-20K-example#tang-primer-20k-dock-pin-constrain)
- [Adafruit #1591 panel drawing, pinout, timing, and backlight](https://cdn-shop.adafruit.com/product-files/1591/Datasheet.pdf)
- [Hirose FH12 connector](https://www.hirose.com/en/product/p/CL0586-0527-7-55)
- [TI TSC2007](https://www.ti.com/lit/ds/symlink/tsc2007.pdf)
- [TI TPS61165](https://www.ti.com/lit/ds/symlink/tps61165.pdf)
- [TI TPS22918](https://www.ti.com/lit/ds/symlink/tps22918.pdf)
