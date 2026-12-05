# C33 on the AMD Kria KV260

The KV260 starter kit carries two C33 designs. The WikiReader runs the
original firmware and card software unchanged. The C33 Linux machine is a
networked system with virtio devices.

# The WikiReader

The fabric holds the WikiReader of the [Primer board](../rtl/boards/tang_primer_20k/README.md):
the C33 core, the S1C33E07 peripherals, the LCD controller, the boot ROM
and flash, and the 16 KiB external memory cache, at the WikiReader's
60 MHz. A board boots the way a WikiReader does: the reset ROM, the MBR
flash from `samo-lib/mbr/make-flash.py`, Grifo (`kernel.elf`), `init.app`,
and the application in `init.ini`, all from a card image.

The board-specific parts are in `rtl/`:

- `kv260_app_axi.sv` connects the cache's DDR3 application port to the PS
  DDR through S_AXI_HP0_FPD, one 16-byte line a beat. The 32 MiB of guest RAM
  is a contiguous buffer allocated by the driver. A read waits for every
  earlier write's response, because AXI doesn't order reads behind writes.
- `kv260_sd_card.sv` is an SPI-mode SDHC card that answers the commands of
  the emulator's card model (`emulator/src/sdcard.c`) byte for byte. The
  ARM side keeps the card's blocks in an image file. The card sends 0xff
  until a requested block arrives in one of two read buffers, and it fetches
  the next block of a multiple-block read while sending the current one.
  A written block goes to the ARM from a third buffer, and the card holds
  the bus busy until the ARM has stored it.
- `kv260_uart.sv` carries the console (57600 baud) and the touch panel's
  serial protocol (9600 baud) between ARM FIFOs and the WikiReader's pins.
  The touch bridge's GT911 probe on I2C fails, so touches arrive in the
  serial protocol.
- `kv260_wikireader.sv` holds these, the AXI-Lite register block, and a
  capture of the panel signals into a 240×208 bitmap. Its header lists the
  registers.
- `kv260_wikireader_bd.v` is the block design's Verilog shell.

`fpga/build.tcl` builds the block design: the Zynq PS with the KV260 SOM
preset, a clocking wizard that makes 60 MHz from the PS's 100 MHz
`pl_clk0`, and a SmartConnect from M_AXI_HPM0_FPD to the registers at
`0xa0000000`. The interrupt is `pl_ps_irq0[0]`, GIC SPI 89.

The ARM side is in `arm/` and `host/`:

- `host/wrhost.c` serves SD requests, moves console bytes and touch
  packets, and reads the panel image, through register accessors that the
  caller supplies.
- `arm/driver/wikireader-kv260.c` allocates the guest RAM, writes its
  address into the fabric, and provides `/dev/wikireader`: the registers
  and the RAM by `mmap`, and the interrupt by `read`, `write` and `poll`
  in the UIO style.
- `arm/wikireaderd.c` serves the card, shows the panel in an SDL window
  with the mouse as the touch panel, and makes the terminal the serial
  console. F1 or S is the search button, F2 or H history, F3 or R random,
  and Ctrl-] quits. `-n` runs without a window, with `-r` guest writes fail,
  `-w` writes them to the image, and by default they are kept in memory.
- `arm/kv260-wikireader.dtso` is the overlay applied with the bitstream:
  the PL clock, the AFI port widths, and the fabric's node.

## Simulate

`make -C kv260 build/fabric-test` builds the fabric with Verilator. The
test plays the ARM side through `host/wrhost.c` on the simulated AXI-Lite
port and models the DDR behind the HP port with a 24-clock (240 ns) read
latency. With reference frames it waits for each frame in the captured
image, checks that the image read over AXI-Lite matches, and types and taps
through the touch FIFO in between.

```sh
cd rtl
../kv260/build/fabric-test --query paris --result-row 1 paris.dmg out.pgm \
    keyboard.pgm search.pgm photo.pgm
```

On the Paris fixture of the [Primer performance section](../rtl/boards/tang_primer_20k/README.md#reproduce-the-paris-checkpoint)
all three frames match the reference emulator and the final frame is
byte-identical to the reference photo frame. The count of AXI error
responses is zero.

| Paris workload | KV260 fabric | Primer | Original hardware model |
| --- | ---: | ---: | ---: |
| Reset to matching keyboard | 908 ms | 882 ms | 1,476 ms |
| Last key to matching search results | 273 ms | 264 ms | 269 ms |
| Tap to matching article frame with photo | 1,655 ms | 1,568 ms | 3,262 ms |

The repository's C33 Linux and its X desktop run on the fabric too. The card
of `linux/x11/run.py` boots through Grifo and the launcher to the BusyBox
shell, with the prompt up 4.03 s after the kernel starts. The test then
types a command that starts X and waits for its windows, taps the xeyes
window, and checks that the pupils moved:

```sh
cd rtl
../kv260/build/fabric-test --clocks 6000000000 --until 'XEYES PASS' \
  --type-after 'C33 BusyBox shell ready on ttyEP0' 'startx >/mnt/sd/xdemo.log 2>&1 & until DISPLAY=:0 /mnt/sd/xwin.bin >/tmp/w 2>&1; do sleep 1; done; cat /tmp/w; DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/tmp/e0; echo X DESKTOP "U"P' \
  --taps-after 'X DESKTOP UP' '234,64' \
  --type-after 'X DESKTOP UP' 'sleep 3; DISPLAY=:0 /mnt/sd/xwin.bin --eyes >/tmp/e1; cat /tmp/e1; if grep -q "XEYES IMAGE" /tmp/e1 && ! cmp -s /tmp/e0 /tmp/e1; then echo XEYES "P"ASS; else echo XEYES "F"AIL; fi' \
  ../linux/artifacts/x11-run/card.img x11.pgm
```

twm, the xterm, xeyes and xvkbd come up with the window geometry and xterm
pixel count of the reference emulator's run, and `XEYES PASS` is printed
29.8 s after reset. The count of AXI error responses is zero, and 34,389
card blocks are read and 386 written. The quotes in the echoed markers keep the
console's echo of the typed command from matching. Typed characters are
3.3 ms apart, because the guest's UART overruns on back-to-back characters
at 57600 baud. The simulation runs at about 0.5 MHz, so the run lasts about
an hour.

## Build the bitstream

Vivado runs on x86-64 Linux. On an Apple silicon Mac, `vm/` makes a Lima
VM with Rosetta and an amd64 Ubuntu container for it; `vm/vivado.yaml`
describes the setup and `vm/run.sh` runs a command in the container. The
free Vivado Basic licence covers the Kria SOMs. Install the KV260 board
files from AMD's board store in Vivado (`xhub::install` of `kv260_som`),
then run the build from `rtl/`:

```sh
make -C kv260 generated
cd rtl && ../kv260/vm/run.sh vivado -mode batch -source ../kv260/fpga/build.tcl \
    -tclargs /tmp/kv260-vivado/build
```

The output directory receives `kv260-wikireader.bit.bin` for the FPGA
manager, the timing and utilization reports, and the checkpoints. The build
runs for about 15 minutes in the VM.

`fpga/kv260.xdc` constrains the signals that cross between the 60 MHz
WikiReader clock and the 100 MHz AXI clock. The cache's mailbox crosses with
a toggle handshake, and the RAM base, the error count and the resets cross
through two-flop synchronizers, so each crossing is held to one AXI period
of datapath delay.

| Vivado 2026.2, xck26-sfvc784-2LV-c | Result |
| --- | ---: |
| WikiReader clock | 60.013 MHz, setup slack 8.06 ns |
| AXI clock (`pl_clk0`) | 100 MHz, setup slack 6.54 ns |
| Worst hold slack | 0.011 ns |
| CLB LUTs | 9,828 (8.4%) |
| CLB registers | 6,897 (2.9%) |
| Block RAM tiles | 24.5 (17%) |
| DSP slices | 5 |

## Run on the board

The board runs Ubuntu for Kria. The guest RAM comes from CMA, so the kernel
must have at least 32 MiB of it (`CmaTotal` in `/proc/meminfo`). Copy
`arm/`, `host/` and `kv260-wikireader.bit.bin` to the board, then:

```sh
sudo apt install build-essential libsdl2-dev device-tree-compiler linux-headers-$(uname -r)
cd arm && make && sudo make install BITSTREAM=../kv260-wikireader.bit.bin
sudo xmutil unloadapp
sudo xmutil loadapp kv260-wikireader
wikireaderd card.img
```

The card image is a WikiReader card, such as one made by
[the ZIM card instructions](../zim/README.md#create-a-card-image).

# The C33 Linux machine

A C33 system for the KV260 starter kit: the C33 soft core in the fabric, its
memory in the board's DDR4, and disk, network and input served by the ARM
side as virtio-mmio devices. The C33 runs the same Linux source as the
WikiReader, with `linux/kv260.config` on top of `wikireader_defconfig`, and
the board is described by `arch/c33/boot/dts/kv260.dts`.

## Machine

The fabric holds copies of the S1C33E07 blocks used by the kernel, at their
S1C33E07 addresses: A0 RAM with the internal video RAM in area 0, the interrupt
controller, the 16-bit timers with timer 0's output wired to timer 5's
external clock, the watchdog, the clock management unit and serial
channel 0.

| Address | Device | Interrupt |
| --- | --- | --- |
| `0x00400000` | virtio-mmio block | port input 0, vector 16 |
| `0x00401000` | virtio-mmio network | port input 1, vector 17 |
| `0x00402000` | virtio-mmio keyboard | port input 2, vector 18 |
| `0x00403000` | virtio-mmio mouse | key input 1, vector 21 |
| `0x00410000` | power register: `0x5555` off, `0x7777` restart | |
| `0x10000000` | DDR4, 2 GiB | |
| `0x8fc00000` | device tree, placed by the loader | |
| `0x8fe00000` | framebuffer, 1024x768 r5g6b5 | |

The loader places the kernel's segments at their physical addresses and the
device tree at `0x8fc00000`, then starts the core at the entry point with
`0xd00dfeed` in `%r6` and the tree's address in `%r7`
(`linux/overlay/Documentation/arch/c33/booting.rst`). The initramfs mounts
the `root=` device from the tree's command line, `/dev/vda`.

## Code

- `virtio/`: the virtio-mmio transport, split virtqueues, and the block,
  network and input devices. Guest memory is reached through a translation
  callback, so the emulator and the ARM-side daemon run the same code.
- `../emulator/src/kv260.c`: `wremu-kv260`, the machine in the emulator,
  with libslirp for the network (`make -C emulator wremu-kv260`).
- `tools/nettest.c`: brings `eth0` up on slirp's network and fetches a page
  over HTTP, for images without network tools.
- `tools/net-test.py`: boots `wremu-kv260` with slirp and checks that a page
  served on the host arrives in the guest.

## Build and test

```sh
# In the build VM: the kernel and kv260.dtb into linux/artifacts/kv260.
WR_ARTIFACTS=$PWD/linux/artifacts/kv260 \
WR_LINUX_CONFIG_FRAGMENT=$PWD/linux/kv260.config ./linux/build.sh

# On the host.
make -C emulator wremu-kv260
emulator/wremu-kv260 -N -k linux/artifacts/kv260/vmlinux \
	-d linux/artifacts/kv260/kv260.dtb -b root.img
kv260/tools/net-test.py --disk root.img
```

`root.img` is an ext4 system image such as `linux.img`, with
`/usr/bin/nettest` installed for the network test. The emulator writes to
it. On the console, Ctrl-] ends the run.

The framebuffer has a node in the tree but has yet to get a driver:
simpledrm depends on an MMU.
