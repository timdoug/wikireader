# WikiReader enclosure

This enclosure fits the custom 106 × 74 mm WikiReader carrier, its socketed Tang Primer 20K, and the Adafruit #1591 resistive display. USB-C power and all four buttons are accessible with the case closed. The enclosure measures 118 × 123 × 27 mm, plus the button and screw heads. Remove the front bezel for microSD and JTAG access.

![Closed enclosure, populated tray with the Primer 20K installed, and a top view with the display outline in yellow](preview.png)

The populated views use the KiCad assembly at its mounting height. The 106 mm carrier and 105.5 mm display account for most of the 118 mm case width. Front to back, the carrier ends 74 mm from its USB edge and the display extends to 99.2 mm. Moving the screen toward the buttons could shorten the enclosure if the flex clears the button guides and still reaches J2. The rendering omits the flexible ribbon and the SO-DIMM socket body. The PCB underside sits 4.5 mm above the tray floor.

## Order one enclosure

Upload each STL separately to JLC3DP, choose millimetres at 100% scale, and select SLA resin. Grey Resin is the intended prototype material. The PCB assembly uses the separate PCBA order flow. [JLC3DP SLA ordering](https://jlc3dp.com/3d-printing/stereolithography) · [Design guidelines](https://jlc3dp.com/help/article/3d-printing-design-guideline)

| Print file | Quantity | Dimensions (mm) |
| --- | ---: | --- |
| [Tray](tray.stl) | 1 | 118 × 123 × 19.5 |
| [Front bezel](bezel.stl) | 1 | 118 × 123 × 13.4, including the button guide |
| [Button plunger](button.stl) | 4 | Ø7.2 × 17.9 |

Supply four **M2 × 8 mm** machine screws and four standard M2 hex nuts for the PCB. For the enclosure, supply four **M3 × 25 mm** fully threaded pan- or button-head screws and four standard M3 hex nuts. Screw lengths are measured under the head. The nuts seat in hex pockets on the outside of the tray. For the panel, use 3–4 mm wide strips of thin double-sided electronics tape, about 0.2 mm thick.

## Fit and assembly

1. Put the M2 nuts in the four inner pockets under the tray. Hold them with removable tape while starting the screws. Seat the carrier on its four posts with USB-C facing the opening. Fasten it and install the Primer and microSD card.
2. With the bezel face down on a soft surface, insert one plunger into each guide from the inside. The broad feet face the switches. Hold the plungers in place while turning the bezel over, then put removable tape across their tips. From left to right with the screen upright, the keys are Reset, Random, Search, and History.
3. Dry-fit the panel face up in the bezel with its ribbon toward the buttons. Feed the entire ribbon through the slot in the bottom of the display pocket. Seat the ribbon in the carrier's J2 latch, with pin 1 aligned and the exposed pads facing the connector contacts. Let the slack form a smooth U toward the USB edge. Check both branches of the flex as you lower the bezel.
4. Fit the M3 nuts in the four outer pockets. Bring the halves together, start the four M3 screws from the front and tighten by hand until the seam closes. Remove the temporary tape. Check that each button clicks and releases and that the USB-C plug seats fully.
5. Once the fit and display tests pass, secure the metal back of the panel to the bezel shelf along its left and right edges with the thin tape. Keep the flex opening clear. For future service, lift the bezel with the panel attached and release J2 before separating the halves.

## Fit checks

The PCB holes, switch axes and J2/J3 positions come from the carrier layout. The LCD pocket allows 0.75 mm per side around the panel's nominal 105.5 × 67.2 mm outline. Its rear shelf carries the panel, keeping assembly pressure off the resistive surface. The design uses 2.5 mm case walls and floor, 0.6 mm radial clearance around each button stem, and a 19 × 12 mm USB opening. [Panel drawing, page 5](https://cdn-shop.adafruit.com/product-files/1591/Datasheet.pdf#page=5)

All three exported STLs were checked for a single watertight solid with consistent winding. CAD intersection checks covered the two shells, the KiCad PCBA STEP including the Primer module, the four resting plungers, the screw shafts, the maximum-size panel centered in its pocket, and a 17 × 9 mm USB plug housing. The flexible ribbon and actual socket stack height still need a physical fit check. Dry-fit before applying panel tape or ordering a batch.

To regenerate the three STLs, install CadQuery 2.8.0 and run `python case.py` from this directory. The editable dimensions and mounting coordinates are in [case.py](case.py).
