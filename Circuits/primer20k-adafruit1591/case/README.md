# WikiReader enclosure

This enclosure fits the custom 106 × 74 mm WikiReader carrier, its socketed Tang Primer 20K, and the Adafruit #1591 resistive display. USB-C, Random, Search, and History are accessible with the case closed. Reset (SW1) is on the carrier under the removable bezel. The enclosure measures 118 × 107 × 27 mm, plus the button and screw heads. Remove the front bezel for microSD and JTAG access.

![Closed enclosure, populated tray with the Primer 20K installed, and a top view with the display outline in yellow and the ribbon clearance model in amber](preview.png)

To see the assembly from a macOS terminal, run `open -a Preview Circuits/primer20k-adafruit1591/case/preview.png` from the repository root. To rotate a printable part, drop its STL into [ViewSTL](https://www.viewstl.com/).

The display sits above the carrier, with its lower edge 16 mm in from the USB edge. It overhangs the opposite PCB edge by 9.2 mm. Removing the external Reset plunger lets the broad end of the ribbon pass over SW1 and beside Random. The populated views use the KiCad assembly at its mounting height. The socket body isn't modeled separately. The PCB underside sits 4.5 mm above the tray floor.

## Order one enclosure

Upload each STL separately to JLC3DP, choose millimetres at 100% scale, and select SLA resin. Grey Resin is the intended prototype material. The PCB assembly uses the separate PCBA order flow. [JLC3DP SLA ordering](https://jlc3dp.com/3d-printing/stereolithography) · [Design guidelines](https://jlc3dp.com/help/article/3d-printing-design-guideline)

| Print file | Quantity | Dimensions (mm) |
| --- | ---: | --- |
| [Tray](tray.stl) | 1 | 118 × 107 × 19.5 |
| [Front bezel](bezel.stl) | 1 | 118 × 107 × 13.4, including the button guide |
| [Button plunger](button.stl) | 3 | Ø7.2 × 17.9 |

Supply four **M2 × 8 mm** machine screws and four standard M2 hex nuts for the PCB. For the enclosure, supply four **M3 × 25 mm** fully threaded pan- or button-head screws and four standard M3 hex nuts. Screw lengths are measured under the head. The nuts seat in hex pockets on the outside of the tray. For the panel, use 3–4 mm wide strips of thin double-sided electronics tape, about 0.2 mm thick.

## Fit and assembly

1. Put the M2 nuts in the four inner pockets under the tray. Hold them with removable tape while starting the screws. Seat the carrier on its four posts with USB-C facing the opening. Fasten it and install the Primer and microSD card.
2. With the bezel face down on a soft surface, insert one plunger into each guide from the inside. The broad feet face the switches. Hold the plungers in place while turning the bezel over, then put removable tape across their tips. From left to right with the screen upright, the three keys are Random, Search, and History.
3. Dry-fit the panel face up in the bezel with its ribbon toward the buttons. Feed the entire ribbon through the slot in the bottom of the display pocket. Seat the ribbon in the carrier's J2 latch, with pin 1 aligned and the exposed pads facing the connector contacts. Guide the wide shoulder over Reset and to the left of the Random plunger. Keep the bonded areas straight. Let the narrow tail turn back toward J2 in a smooth U near the front wall. Check the fold as you lower the bezel.
4. Fit the M3 nuts in the four outer pockets. Bring the halves together, start the four M3 screws from the front and tighten by hand until the seam closes. Remove the temporary tape. Check that each button clicks and releases and that the USB-C plug seats fully.
5. Once the fit and display tests pass, secure the metal back of the panel to the bezel shelf along its left and right edges with the thin tape. Keep the flex opening clear. For future service, lift the bezel with the panel attached and release J2 before separating the halves.

## Fit checks

The PCB holes, switch axes and J2/J3 positions come from the carrier layout. The LCD pocket allows 0.75 mm per side around the panel's nominal 105.5 × 67.2 mm outline. Its rear shelf carries the panel, keeping assembly pressure off the resistive surface. The design uses 2.5 mm case walls and floor, 0.6 mm radial clearance around each button stem, and a 19 × 12 mm USB opening. [Panel drawing, page 5](https://cdn-shop.adafruit.com/product-files/1591/Datasheet.pdf#page=5)

All three exported STLs were checked for a single watertight solid with consistent winding. CAD intersection checks covered the two shells, the KiCad PCBA STEP including the Primer module, the three resting plungers, the screw shafts, the maximum-size panel centered in its pocket, and a 17 × 9 mm USB plug housing. The flexible ribbon and actual socket stack height still need a physical fit check. Dry-fit before applying panel tape or ordering a batch.

The [ribbon clearance model](check_ribbon.py) checks a candidate route using the drawing’s 45.9 ± 0.5 mm length. It bounds the branched shoulder as a single sheet and allows 0.3 mm thickness throughout. At nominal length the narrow tail begins its return bend 23.2 mm from the glass with a 3.2 mm centerline radius. With the panel centered and the keys at rest, the smallest calculated clearances across the two length limits and nominal length are 0.68 mm to the tray and 1.25 mm to Random. The model assumes a seated tip position at J2. Confirm the fold, stiffened areas, and freedom of the keys on the first physical assembly.

Run `python check_ribbon.py` to repeat the enclosure checks. To include PCBA interference up to the J2 mouth, export the carrier using `kicad-cli pcb export step --user-origin 50x114mm --subst-models` and pass the STEP path to the script.

To regenerate the three STLs, install CadQuery 2.8.0 and run `python case.py` from this directory. The editable dimensions and mounting coordinates are in [case.py](case.py).
