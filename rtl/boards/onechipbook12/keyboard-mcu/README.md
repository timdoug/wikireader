# Keyboard controller firmware

Firmware for the STC8G2K32S2 that scans the keyboard of the OneChipBook-12,
sends PS/2 codes to the FPGA, measures the battery and sends text to the
display chip. It replaces the vendor firmware.

| File | Contents |
| --- | --- |
| `keyboard.c` | The firmware |
| `emu.c` | STC8G emulator: key matrix, PS/2 host, battery, display link, USB serial port, data flash |
| `test.py` | 15 tests in the emulator |

`make` needs sdcc. `make check` builds the emulator and runs the tests, in
about 40 s.

## Fn keys

| Keys | Action |
| --- | --- |
| Fn+1 | Picture on the LCD or the VGA socket |
| Fn+3 | Keyboard backlight |
| Fn+4 | Built-in or external PS/2 keyboard |
| Fn+R | FPGA reset, 1 s |
| Fn+F3 | Key mapping page |
| Fn+F4 | Menu of the display: arrows, Enter and Backspace; closes after 30 s without a key |
| Fn+F5 | Status page |
| Fn+Left, Right, Up, Down | Home, End, Page Up, Page Down |

Esc or the same Fn keys close a page. While a page is open, keys go to the page
and not to the FPGA. On the mapping page, Fn+R-Ctrl, Fn+INS and Fn+KANA (F7)
step through Ctrl or INS, KANA, HOME, GRAPH, SELECT and Alt. The keyboard has
no Alt key otherwise. The choices are stored in data flash, in the format of the
vendor firmware.

## Differences from the vendor firmware

- Keys are scanned while text goes to the display. The vendor firmware loses
  keys for 0.27 s in every 0.8 s when the battery is low.
- The low battery message appears below 3.3 V for 5 s in every minute, and never
  while charging.
- Every press has a release, including Page Up, Page Down and keys held during a
  change to the external keyboard.
- The newest key repeats, also with Shift. Modifiers don't repeat.
- The matrix has no diodes. Three keys on the corners of a rectangle look like
  four; the ambiguous press waits until another key is released.
- Contact bounce is filtered.
- F12 works with and without Fn. In the MSX core F12 changes the CPU speed.
- The percentage follows a lithium discharge curve. The vendor firmware uses a
  straight line from 3.0 V to 4.0 V.
- INS and KANA send the right codes after a mapping change.
- PS/2 commands follow the standard: repeat rate, disable, code set, resend.
  The FPGA build in this directory answers commands itself and sends none.

## Battery report

The controller sends the battery state over PS/2, 2 s after power-up, then
every 10 s and about 2 s after a change. A report consists of the "fake shift"
codes of PC keyboards, which Grifo, NuttX and the `atkbd` driver of Linux
ignore:

| Codes | Meaning |
| --- | --- |
| `E0 12` | Start |
| `E0 59` | Bit 1 |
| `E0 F0 59` | Bit 0 |

24 bits follow the start, most significant bit first:

| Byte | Contents |
| --- | --- |
| 0 | Bits 7:1 percent, bit 0 set while charging |
| 1 | (millivolts - 2500) / 10 |
| 2 | Byte 0 xor byte 1 xor 0xA5 |

A report takes about 0.2 s. Other key codes can come between two codes of a
report; a receiver ignores them. Print Screen also starts with `E0 12`, so a
report is valid only with 24 bits and the right byte 2.

## Flashing

USB-C connects the boot ROM of the controller to a CH340 serial port.

```
stcgal -P stc8g -p /dev/cu.usbserial-110 -t 11059.2 build/keyboard.bin
```

With the vendor firmware installed, start stcgal first, then switch the laptop
off and on. This firmware recognizes the sync bytes of stcgal and enters the
boot ROM without a power cycle. The boot ROM also answers at every power-up, so a
broken image can be replaced. The installed firmware can't be read back.

At 2400 baud, a `?` on the same port is answered with the battery voltage,
percentage and charge state.

## Notes

- The boot ROM leaves the factory value of the voltage reference at internal RAM
  0xEF. The startup code of sdcc would clear it; `clear_ram()` replaces that
  code.
- The PS/2 clock period is 80 us. The receiver in `keyboard.sv` restarts a frame
  after 100 us without an edge.
- Bytes are 1 ms apart inside a code and codes 5 ms apart, because the keyboard
  port of the FPGA holds four bytes.
- Writing data flash stops the CPU for 5 ms, so the firmware waits for an idle
  PS/2 port.
