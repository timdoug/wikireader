# CH552G USB-Blaster firmware

Firmware for a cheap USB-Blaster clone with a single CH552G, used with
`../ocb-epcs.c` to program the OneChipBook-12 over Active Serial. The stock
firmware on the clone pulled D+ up and never answered a USB request.

The source is [dougg3/CH55x-USB-Blaster](https://github.com/dougg3/CH55x-USB-Blaster)
(MIT) at the commit in `build.sh`, with `blaster.patch` applied:

- Bit 5 of a bit-bang byte is output enable. With the bit clear, and from
  power-up, DCLK, nCONFIG, nCE, nCS and ASDI are high impedance, so the FPGA
  can configure from the EPCS with the cable attached.
- The same pins float on a USB reset and on suspend.
- The activity LED is active high on this board.
- A packet waits, and the endpoint answers NAK, until the 128-byte reply
  buffer has room for 64 more replies.
- The FTDI reset request drops waiting replies and input and leaves shift
  mode. The two purge requests drop waiting replies.
- SET_CONFIGURATION restarts both endpoints at DATA0, an empty OUT packet
  leaves the endpoint ready, and the interrupt handler clears only the flags
  it has handled.
- The latency timer can be set and read.

`usb_blaster.bin` is the built image (SDCC 4.6.0). `./build.sh` rebuilds it
and compares the result.

## Board

A blue board with a mini-USB socket, a five-hole header and the text
"BLASTER" in copper. The supply is 3.3 V, so the clock is 16 MHz.

| 10-pin header | Active Serial | CH552G |
| --- | --- | --- |
| 1 | DCLK | P1.7 |
| 3 | CONF_DONE | P1.6 |
| 5 | nCONFIG | P3.2 |
| 6 | nCE | P3.4 |
| 7 | DATAOUT | P3.3 |
| 8 | nCS | P1.4 |
| 9 | ASDI | P1.5 |
| 2, 10 | GND | |
| 4 | not connected | |

The activity LED is on P1.1.

## Flashing

The bootloader starts when P1.5 is low at power-up:

1. Detach the cable from the target and unplug USB.
2. Hold a 1 kΩ resistor between pins 9 and 10 of the 10-pin header.
3. Plug in USB, wait two seconds and remove the resistor. The USB ID is
   4348:55e0.
4. Write, verify and restart, using `ch55xtool` from PyPI:

```sh
ch55xtool -f usb_blaster.bin --verify_flash -r
```

The bootloader times out within seconds, so have the command ready. After
the restart the USB ID is 09fb:6001. `ch55xtool` 1.0.4 can end with a USB
error after "Finalize communication" because the chip restarts before
replying; the flash is already written and verified by then. The CH552 is
rated for about 200 flash cycles.

`check.py` tests the flashed firmware over USB with the cable detached from
any target. Shift reads in 62-byte packets run at about 52 KB/s, so the
512 KB EPCS4 takes about ten seconds to read.
