# Keyboard controller firmware

Firmware for the STC8G2K32S2 that scans the keyboard of the OneChipBook-12,
measures the battery, sends text to the display chip and passes the USB-C
serial port on. It exchanges messages with the FPGA over two wires. It replaces
the vendor firmware, and it needs an FPGA build with `../keyboard.sv`.

| File | Contents |
| --- | --- |
| `keyboard.c` | The firmware |
| `stc8.c`, `stc8.h` | STC8G model: key matrix, battery, display link, USB serial port, data flash |
| `bench.cpp` | The firmware in that model, `../keyboard.sv` in Verilator and a guest, driven by a scenario |
| `test.py` | 17 tests in the bench |

`make` needs sdcc. `make check` also needs Verilator and takes about a minute.

## Keys

| Keys | Action |
| --- | --- |
| F1, F2, F3 | The search, history and random buttons of the WikiReader |
| F4 | Show or hide the pointer |
| Arrows, while the pointer shows | Move it, four dots at a press and eight at each repeat |
| Enter, while the pointer shows | Touch the panel; arrows drag |
| Esc, while the pointer shows | Hide the pointer |
| Fn+1 | Picture on the LCD or the VGA socket |
| Fn+3 | Keyboard backlight |
| Fn+R | FPGA reset, 1 s |
| Fn+F3 | Key mapping page |
| Fn+F4 | Menu of the display: arrows, Enter and Backspace; closes after 30 s without a key |
| Fn+F5 | Status page |
| Fn+Left, Right, Up, Down | Home, End, Page Up, Page Down |

All other keys go to the guest. Esc or the same Fn keys close a page. While a
page is open, keys go to the page and not to the FPGA. On the mapping page,
Fn+R-Ctrl, Fn+INS and Fn+KANA step through Ctrl or INS, F7, HOME, F6, F8 and
Alt. The keyboard has no Alt key otherwise. The choices are stored in data
flash.

The matrix has no diodes. Three keys on the corners of a rectangle look like
four; the ambiguous press waits until another key is released. Contact bounce
is filtered. The newest key repeats, and modifiers don't.

The low battery message appears below 3.3 V for 5 s in every minute, and never
while charging. The percentage follows a lithium discharge curve.

## Link

The two wires were the PS/2 clock and data. They are also in the PS/2 socket,
which has to stay empty.

| Controller | FPGA | Use |
| --- | --- | --- |
| P1.3 | 68 | Clock, driven by the controller |
| P1.4 | 67 | Data, both directions |

An exchange takes about 45 us: a 32-bit frame from the controller, then a 32-bit
frame from the FPGA. There is one each millisecond, and more right after a
message. `../keyboard.sv` has the format of a frame.

Each frame has a CRC, and a message is sent again until its sequence bit is
confirmed. A side that can't take a message yet doesn't confirm it. The FPGA has
one slot in each direction, and the queues are in the controller: 31 key
messages, and 127 serial bytes each way. While the guest doesn't read, keys wait;
the buttons, the pointer and the Fn keys keep working.

After a reset the FPGA answers with type 31 until the controller sends type 31.
The controller then drops the old keys and sends the state again.

### Messages to the guest

| Type | Name | Data byte 0 | Data byte 1 |
| --- | --- | --- | --- |
| 1 | Key | USB HID usage | 0 up, 1 down, 2 repeat |
| 2 | Version | Major | Minor |
| 3 | Voltage | Millivolts, low byte | High byte |
| 4 | Charge | Percent | 1 while charging |
| 5 | Switches | Bit 0 backlight, bit 1 Caps Lock light, bit 2 VGA output | |
| 6 | Serial data | Byte | |
| 7 | Serial data | First byte | Second byte |
| 8 | Serial break | | |

Types 32 to 63 have the buttons and the pointer and stay in the FPGA.

### Messages from the guest

| Type | Name | Data byte 0 | Data byte 1 |
| --- | --- | --- | --- |
| 1 | Hello | | |
| 2 | Set | 0 backlight, 1 Caps Lock light, 2 VGA output, 3 serial port | 0 or 1 |
| 3 | Display cell | Row × 32 + column | Character |
| 4 | Display show | Seconds, 60 at most; 0 clears the text | |
| 6 | Serial data | Byte | |
| 7 | Serial data | First byte | Second byte |

A driver starts with Hello. The controller drops the waiting keys and serial
bytes, switches the serial port and the Caps Lock light off, and sends Version,
Switches, Voltage and Charge. A driver ignores everything before Version: it was
for the last one. Voltage and Charge follow every 10 s, and about 2 s after a
change.

The display text has eight rows of 32 characters. It waits while a page is open.

## USB-C serial port

The CH340 behind the USB-C socket runs at 115200 baud. Once the guest has
switched the serial port on, all bytes pass through. Before that, a `?` is
answered with the version, the battery state and the state of the link.

## Flashing

The CH340 also reaches the boot ROM of the controller.

```
stcgal -P stc8g -p /dev/cu.usbserial-110 -t 11059.2 build/keyboard.bin
```

With the vendor firmware installed, start stcgal first, then switch the laptop
off and on. This firmware recognizes the sync bytes of stcgal and enters the
boot ROM without a power cycle. At 115200 baud each of them arrives as two
breaks, and 20 breaks without another byte between them start the boot ROM. The
boot ROM also answers at every power-up, so a broken image can be replaced. The
installed firmware can't be read back.

## Notes

- The boot ROM leaves the factory value of the voltage reference at internal RAM
  0xEF. The startup code of sdcc would clear it; `clear_ram()` replaces that
  code.
- Writing data flash stops the CPU for 5 ms.
- An FPGA build with a PS/2 receiver drops the frames of this firmware: until the
  FPGA answers, only type 31 is sent, with 1 bits at the places of the start bits.
- Commit a05aa12e has version 1.0, which speaks PS/2.
