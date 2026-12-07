# OneChipBook-12

The OneChipBook-12 is a laptop-shaped FPGA board built around an Altera
**EP1C12Q240C8N** (Cyclone, 12,060 logic elements, 52 M4K blocks of
4,608 bits, two PLLs, no multipliers). It has 32 MB of 16-bit SDR SDRAM, a
1024×768 LCD fed by VGA through an RTD2270 scaler, a PS/2 keyboard, a
microSD slot and an EPCS4 configuration flash. The board's SDRAM matches
the S1C33E07's memory interface, so this target is the original machine
without a cache.

This directory holds the toolchain setup and a fit of the C33 core. The
board top level comes next.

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
