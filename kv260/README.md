# C33 on the AMD Kria KV260

The KV260 starter kit carries two C33 designs. The WikiReader runs the
original firmware and card software unchanged. The C33 Linux machine is a
networked system with virtio devices.

# The WikiReader

The fabric holds the WikiReader of the [Primer board](../rtl/boards/tang_primer_20k/README.md):
the C33 core, the S1C33E07 peripherals, the LCD controller, the boot ROM
and flash, and the external memory cache, here 64 KiB, clocked at
140 MHz. The 16-bit timers count at the WikiReader's 60 MHz, so Grifo, the
applications and Linux keep their timing. A board boots the way a
WikiReader does: the reset ROM, the MBR
flash from `samo-lib/mbr/make-flash.py`, Grifo (`kernel.elf`), `init.app`,
and the application in `init.ini`, all from a card image.

The board-specific parts are in `rtl/`:

- `kv260_l2.sv` is a 1 MiB second-level cache between the first-level
  cache's DDR3 application port and the PS DDR, reached through
  S_AXI_HP0_FPD: four ways of 4096 sets of 64-byte lines in UltraRAM,
  write-back with tree pseudo-LRU replacement. The tags
  and the four ways are read together, so a read hit is answered in the
  clock after its request. A full 16-byte store miss writes one beat to
  DDR. Other misses move whole lines as four-beat bursts. A read returns
  on the requested beat while the remaining beats fill the cache. The
  32 MiB of guest RAM is a contiguous buffer allocated by the driver. A line
  read waits for every earlier write's response, because AXI doesn't order
  reads behind writes.
- `kv260_sd_card.sv` is an SPI-mode SDHC card that answers the commands of
  the emulator's card model (`emulator/src/sdcard.c`) byte for byte. While
  the card alone is selected, the SPI controller exchanges whole bytes with
  it over a parallel link, one every three clocks, instead of shifting them
  on SCK. The ARM side keeps the card's blocks in an image file. The card sends 0xff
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
  registers. It sets the shared RTL's board options: `SD_LINK` for the
  card's byte link, `TIMER_HZ` for the timers' 60 MHz, and `SAME_CLOCK`,
  which runs the first-level cache's mailbox on the CPU clock, ends a line
  read in the clock its data returns, and answers a fetch from a line being
  filled with the returned data.
- `kv260_wikireader_bd.v` is the block design's Verilog shell.

`fpga/build.tcl` builds the block design: the Zynq PS with the KV260 SOM
preset, a clocking wizard that makes the WikiReader clock from the PS's
100 MHz `pl_clk0`, and a SmartConnect from M_AXI_HPM0_FPD to the registers
at `0xa0000000`. The WikiReader clock also runs both AXI ports, so the
fabric has one clock domain. The interrupt is `pl_ps_irq0[0]`, GIC SPI 89.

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
  The window is redrawn only when the panel image changes.
- Grifo powers the WikiReader off after two idle minutes by driving P63
  high. The fabric then holds the guest in reset and the window goes blank,
  and a click in it boots the WikiReader from the flash again: a touch
  written while the guest is off switches the power on and is dropped.
- `arm/kv260-wikireader.dtso` is the overlay applied with the bitstream:
  the PL clock, the AFI port widths, and the fabric's node.

## Simulate

`make -C kv260 build/fabric-test` builds the fabric with Verilator at
140 MHz; `make -C kv260 BUILD=build-100 CLOCK_HZ=100000000 build-100/fabric-test`
builds it for another clock. The test plays the ARM side through
`host/wrhost.c` on the simulated AXI-Lite port and models the DDR behind
the HP port with a 240 ns read latency and four-beat bursts. With reference
frames it waits for each frame in the captured image, checks that the image
read over AXI-Lite matches, and types and taps through the touch FIFO in
between. `--profile-every` and `--profile-at` print where the cycles went:
retired instructions, waits for the second-level cache or DDR on fetches
and loads, sleep and pipeline stalls, with the card blocks read and the
second-level cache's requests, misses and write-backs.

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
| Reset to matching keyboard | 297 ms | 882 ms | 1,476 ms |
| Tap to matching article frame with photo | 642 ms | 1,568 ms | 3,262 ms |

The repository's C33 Linux and its X desktop run on the fabric too. The card
of `linux/x11/run.py` boots through Grifo and the launcher to the BusyBox
shell. The test then types a command that starts X and waits for its
windows, taps the xeyes window, and checks that the pupils moved:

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
12.48 s after reset, a time that includes the test's own waits. The count of
AXI error responses is zero, and 38,381 card blocks are read and 127
written. The quotes in the echoed markers keep the console's echo of the
typed command from matching. Typed characters are 3.3 ms of guest time
apart, because the guest's UART overruns on back-to-back characters at
57600 baud. The simulation runs at about 1.4 MHz, so the run lasts about
20 minutes.

To time the boot to the desktop, `wr.blank=0` on the card's `init.ini`
line keeps the panel on. The test types a plain `startx`, prints a cycle
profile for each second, and stops when the panel matches a frame of the
finished desktop captured by an earlier run:

```sh
cd rtl
../kv260/build/fabric-test --clocks 1400000000 --profile-every 1000 \
  --profile-at 'C33 BusyBox shell ready on ttyEP0' \
  --type-after 'C33 BusyBox shell ready on ttyEP0' 'startx >/dev/null 2>&1' \
  --until-frame desktop.pgm card.img out.pgm
```

The shell is ready 1.00 s after reset, and twm, the xterm, xeyes and the
on-screen keyboard are drawn 5.18 s after reset, a time that includes the
second the test waits before typing. While X starts, about 70% of the
cycles retire an instruction, and the rest go to cache misses, branch and
load bubbles, and waits for card blocks.

## Compared with the Primer and the original hardware

All three run the same flash, Grifo, firmware and card images. The
original hardware figures come from the repository's emulator, whose
timing model is fitted to the device.

| | Original WikiReader | Primer | KV260 |
| --- | --- | --- | --- |
| CPU | Epson S1C33E07 | Pipelined C33 core | The Primer's core |
| CPU clock | 60 MHz | 60 MHz | 140 MHz |
| Guest RAM | 32 MiB SDRAM | 32 MiB of the DDR3 | 32 MiB of the PS DDR4, over AXI |
| First-level cache | None: code runs from SDRAM through a 16-byte instruction queue, and software places hot code and data in on-chip RAM | 16 KiB, direct-mapped, write-through, 16-byte lines | 64 KiB, same organization |
| Second-level cache | None | None | 1 MiB, 4-way, write-back, 64-byte lines |
| Clock domains | One | CPU and DDR3 controller | One |
| SD card | SPI, one bit per SCK | SPI, one bit per SCK | Byte link, one byte every three clocks |
| 16-bit timers | 60 MHz | 60 MHz | 60 MHz, from a tick enable |
| Reset to BusyBox shell | 8.01 s | 5.62 s | 1.00 s |

On the original hardware about 70% of the cycles are SDRAM wait states. The
Primer's 16 KiB cache is bounded by block RAM, all 46 blocks of which are
in use, and its clock by the cache tag path at about 60 MHz. The KV260
build uses 9% of the LUTs and half of the UltraRAM, almost all of it the
second-level cache.

With the second-level cache, the DDR latency barely moves the totals:
raising the modeled read latency from 14 to 24 clocks adds 2.4% to the
clocks to the shell, so the cycle counts stay flat as the clock rises.
The first-level cache is write-through: on Paris it sends 4.6 million
writes to the second-level cache against 0.32 million line reads, and the
stores cost about 1 to 3% of the time. X startup is CPU-bound; replacing
`startx`'s one-second socket poll with a ready signal leaves the desktop
time unchanged. Part of X startup sleeps on card blocks. The simulator serves each
512-byte block through 128 AXI-Lite data transfers plus control accesses.
A board run also includes ARM interrupt delivery, scheduling and file I/O.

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
    -tclargs /tmp/kv260-vivado/build [MHZ]
```

MHZ is the requested WikiReader clock. The output directory receives
`kv260-wikireader.bit.bin` for the FPGA manager, the timing and utilization
reports, and the checkpoints. Set `VIVADO_CPUS=0.7` in the build environment
to cap the container at 70% of one core while it runs.

Both KV260 builds include the [carrier fan connection](#temperature-and-fan-speed).
The build checks the physical pin and traces the implemented net back
to the timer before writing a bitstream. See `io.rpt` in the output
directory for the pin assignment.

| Earlier scalar build, Vivado 2026.2, xck26-sfvc784-2LV-c | Result |
| --- | ---: |
| WikiReader clock | 140.028 MHz, setup slack 0.452 ns |
| Worst hold slack | 0.011 ns |
| CLB LUTs | 10,781 (9.2%) |
| CLB registers | 6,855 (2.9%) |
| Block RAM tiles | 37.5 (26%) |
| UltraRAM blocks | 33 (52%) |
| DSP slices | 5 |

In that build the slowest paths ran from the second-level cache's state to the UltraRAM
write data, 82% of it routing. The same RTL met timing at 120 MHz with
1.39 ns of slack.

## Linux boot and CPU performance

For Linux, use scalar fetch with the short menu. At 160 MHz it reached
the simulated shell 77 ms earlier (8.5%) and the X desktop 90 ms earlier
(1.9%) than the previous scalar image. Paired fetch is an option for
WikiReader workloads. It cut 19 ms (3.3%) from opening the Paris article,
but took 39 ms longer to reach the shell than scalar fetch with the same
menu. Its 1 MiB MD5 time was within 0.3% of the previous image.

The Linux flash option shortens the menu to one group of four spinner ticks.
Held buttons and received serial input still select the menu or an alternate
loader. The reset ROM, MBR, serial-number field and file loader retain their
stock bytes. To build the short-menu flash and a 160 MHz FPGA image from
the repository root, with the C33 toolchain and firmware libraries built:

```sh
mkdir -p kv260/build
python3 samo-lib/mbr/make-flash.py --short-menu kv260/build/linux-fast.rom
make -C kv260 fpga FLASH="$PWD/kv260/build/linux-fast.rom" CLOCK_HZ=160000000 \
    POST_ROUTE_GUARD_NS=0.75 FPGA_OUT=/tmp/kv260-vivado/linux-fast
```

`PIPE_RAM_WRITE=1` registers the write into internal RAM. Byte forwarding
preserves the data seen by the next instruction fetch, display read or CPU
load when addresses overlap. `WIDE_FETCH=1` fetches two halfwords from the
same aligned word. When the low halfword is EXT, it can retire with an
immediate or register ALU instruction, an eligible load or store, or a
second EXT in the high halfword. Longer prefix chains still take the
architectural exception.
Fetching at a high-halfword target discards the preceding halfword.
Delay slots consume prefixes and their extended instruction in order.
Both switches also work with the Verilator build for comparisons at the
same clock and cache sizes. The WikiReader default is scalar fetch with registered RAM
writes. Add `WIDE_FETCH=1` and choose a separate `FPGA_OUT` to build the
paired core.

| 160 MHz fabric simulation | Previous scalar, stock menu | Scalar, short menu | Paired, short menu |
| --- | ---: | ---: | ---: |
| Reset to BusyBox shell | 900.1 ms | 823.2 ms | 861.9 ms |
| Reset to matching X desktop frame | 4.818 s | 4.728 s | 4.758 s |
| Reset to Paris keyboard | 277 ms | 202 ms | 192 ms |
| Paris tap to matching article | 575 ms | 575 ms | 556 ms |
| BusyBox 1 MiB MD5 pipeline | 195.38 ms | 199.12 ms | 194.88 ms |

Changing only the menu on the previous scalar simulator also produced
823.2 ms to the shell, exactly the cycle count with registered RAM writes.
The paired core with the stock menu took 938.8 ms. Across both CPU modes,
the menu cut about 77 ms from boot.

The DDR model uses 240 ns read latency. The shell benchmark stops at the
BusyBox ready banner. The MD5 interval uses the exact console marker
clocks around `dd if=/dev/zero bs=4096 count=256 | md5sum`. All three
hashes matched. The desktop and Paris runs checked the captured panel
against the same reference images. All runs finished with zero AXI errors.

The C33 retirement traces also matched the reference emulator on directed,
compiled and randomized programs, with and without memory stalls. The
directed tests cover interrupts at a paired prefix and a delayed branch
whose slot contains an extended instruction. To repeat the core checks,
run `make -C rtl test test-compiled test-random CORE_WIDE_FETCH=0`, then
repeat with `CORE_WIDE_FETCH=1`.

Both 160 MHz bitstreams meet setup and hold timing. The optional post-route
pass works under extra setup uncertainty and restores the nominal clock
constraints before packaging. These builds used a 0.75 ns guard.

| Routed design at 160.039 MHz | Previous scalar | Scalar, short menu | Paired, short menu |
| --- | ---: | ---: | ---: |
| Worst setup slack | +0.652 ns | +0.665 ns | +0.613 ns |
| Worst hold slack | +0.015 ns | +0.004 ns | +0.004 ns |
| CLB LUTs | 10,770 (9.20%) | 10,955 (9.35%) | 11,154 (9.52%) |
| Block RAM tiles | 37.5 / 144 | 45.5 / 144 | 45.5 / 144 |
| UltraRAM blocks | 33 / 64 | 33 / 64 | 33 / 64 |
| DSP slices | 5 / 1,248 | 5 / 1,248 | 5 / 1,248 |

Registering RAM writes moved the old stack-pointer-to-RAM-write critical
path. The slowest scalar path now runs from internal RAM to the SD DMA
state register. With paired fetch it runs from the cache tag RAM to the
upper-instruction queue enable. Compared with the previous scalar image,
the new scalar image gained 0.013 ns of setup slack and gave up 0.011 ns
of hold slack. Rechecking each routed image using the PS clock as the
sole 100 MHz reference gave the same margins, with every internal timing
endpoint constrained. Both retain the previous build's Vivado warning
about a LUT driving an asynchronous reset and its MMCM placement advisory.
Timing at a higher clock hasn't been verified.

In the CPU microbenchmarks at 60 MHz, `ext2` took 20 cycles per pass
with wide fetch and 28 with scalar fetch in both cached external and
internal RAM. The ALU loop took 12 cycles in both modes. Run
`make -C rtl primer-perf CORE_WIDE_FETCH=1` and repeat with
`CORE_WIDE_FETCH=0` to compare them using the Primer memory model.

## Run on the board

The board runs Ubuntu for Kria. The WikiReader's RAM comes from CMA, so
the kernel needs at least 32 MiB of it (`CmaTotal` in `/proc/meminfo`).
Ubuntu 24.04 on our KV260 reserves 800 MiB. Copy `arm/`, `host/`,
`virtio/` and `kv260-wikireader.bit.bin` to the board and run

```sh
sudo apt install build-essential libsdl2-dev libdrm-dev device-tree-compiler linux-headers-$(uname -r)
cd arm && make && sudo make install BITSTREAM=../kv260-wikireader.bit.bin
sudo xmutil unloadapp
sudo xmutil loadapp kv260-wikireader
sudo wikireaderd card.img
```

`-o` shows the panel on the display output of the board instead, the HDMI
and DisplayPort connectors, in the mode the console uses. A USB mouse moves a
pointer, with the left button as the finger on the panel, and the search,
history and random buttons are drawn at the right of the panel. F1 or S, F2
or H and F3 or R on a USB keyboard are the same buttons. The daemon grabs
the USB mice and keyboards, including devices plugged in later, and puts
the console back on the output on exit. The ARM draws the changed rows of
the panel into a framebuffer of the PS display controller (`arm/wr-board.c`).

```sh
sudo wikireaderd -o card.img
```

`tools/serial-console.py` logs the serial console of the board to a file
and sends text from a FIFO to it, for scripted access when the network is
down.

`/dev/wikireader` is readable by root only, so the daemon runs under sudo.
Ubuntu Server has no desktop; to show the window on another machine's X
server, such as XQuartz on a Mac, run it over a compressed ssh:

```sh
ssh -C -Y ubuntu@kv260 'sudo --preserve-env=DISPLAY XAUTHORITY=$HOME/.Xauthority \
    SDL_RENDER_DRIVER=software SDL_FRAMEBUFFER_ACCELERATION=0 \
    LD_PRELOAD=/usr/local/lib/wikireader-noshm.so wikireaderd card.img'
```

The two SDL settings keep SDL off GLX, since creating a GLX context in
XQuartz over ssh fails, and `wikireader-noshm.so` keeps it off MIT-SHM
(see `arm/noshm.c`). The whole window, 1.8 MB at the default scale of 3,
is sent for each redraw; with `-C` the boot to the ZIM reader passes
44 KB instead of 1.8 MB.

For SD service timing, run `wikireaderd -n -p card.img`, boot to the desired
milestone, then press Ctrl-]. The daemon reports separate read and write
counts, means and maxima. The fabric latches the number of clocks from
request assertion through completion at `0x4c` and reports its configured
frequency at `0x50`. Durations saturate at `0xffffffff` clocks (26.84 s at
160 MHz). The measurement includes ARM wakeup, file access and
the transfer through the AXI-Lite buffer. In the simulator, `--sd-profile`
checks the counter against the observed request duration on each completion.
During the scalar boot it checked 13,511 reads and 77 writes, averaging
3.30 µs per block in the host model. On the board, under Ubuntu 24.04 with
the card image on the SD card, the boot to the ZIM reader read 1,426
blocks at 29.7 µs mean and 97 µs maximum.

`0x54` holds the address of the last retired instruction and `0x58` the
count of retired instructions, for finding where the CPU is on the board.

The card image is a WikiReader card, such as one made by
[the ZIM card instructions](../zim/README.md#create-a-card-image).

# The C33 Linux machine

A C33 system for the KV260 starter kit: the C33 soft core in the fabric, its
memory in the board's DDR4, and disk, network and input served by the ARM
side as virtio-mmio devices. The C33 runs the same Linux source as the
WikiReader, with `linux/kv260.config` on top of `wikireader_defconfig`, and
the board is described by `arch/c33/boot/dts/kv260.dts`.

The MMU build can also run [one kernel on two or four C33 CPUs](SMP.md).
The FPGA implements each processor and its private caches. The CPUs share
the existing memory and devices. The default build still has one CPU.

### Where the desktop runs

Open Dillo, load a page and drag the window. Each step uses a different
part of the board.

| Work | C33 Linux and the FPGA | ARM Linux and the fixed-function hardware |
| --- | --- | --- |
| Boot | The boot ROM enters the C33 kernel. It mounts the root disk, starts Xorg and runs the applications. | `c33-linuxd` loads the kernel and device tree, sets up guest RAM and starts the core. |
| Read a page | Dillo handles HTTP and layout. C33 Linux owns the filesystem, sockets and TCP/IP. | Virtio block serves `linux.img`. Virtio net uses TAP and can offload [checksums](#network-checksums) and [TCP segmentation](#tcp-segmentation-on-linux-tap). |
| Paint | FLTK, Xft, Xorg and Pixman draw on the C33. [Mesa](#opengl-on-the-c33) also runs here. The core has pixel instructions and optional single-precision arithmetic. | ARM Linux sets up the display mode. The display controller [reads the RGB565 surface](#direct-scanout) in DDR4 for HDMI or DisplayPort. |
| Move the window | Libinput, Xorg and Fluxbox handle input and move the saved window pixels. | The daemon reads USB input and sends virtio events. With `-o` it doesn't copy the frames. |
| Execute and wait | The core, MMU, caches, interrupt controller and interval timers run in [the fabric](#the-fabric). | The memory controller serves DDR4. The daemon supplies the boot time, virtio entropy and serial console. |

The [five virtio devices](#device-map) are block, network, keyboard,
mouse and RNG. Graphics operations don't go through virtio. An application can
redraw from memory without a round trip to an ARM process.

## Machine

The fabric holds copies of the S1C33E07 blocks used by the kernel, at their
S1C33E07 addresses: A0 RAM with the internal video RAM in area 0, the interrupt
controller, the 16-bit timers with timer 0's output wired to timer 5's
external clock, the watchdog, the clock management unit and serial
channel 0.

The Linux fabric builds timer channels 0 and 5 for the clocksource,
2 for clock events and 3 for suspend wakeup. The KV260 device tree
doesn't enable clients on 1 and 4. Their channel registers read zero
and their compare outputs stay low. Set `TIMER_CHANNELS` in
`rtl/kv260_linux_io.sv` to `6'h3f` for a design using all six. Vivado
2026.2 synthesized this I/O block alone at 1,239 LUTs and 898 registers,
down from 1,510 LUTs and 1,104 registers with all six channels.

### CPU and timer clocks

The single-core Linux FPGA and Verilator builds default to 175 MHz
with split 128 KiB caches. The [SMP builds](SMP.md#fpga-build) target
120 MHz for two cores and 160 MHz for four. The [performance
notes](PERFORMANCE.md) compare the routed designs and distinguish
simulation results from board tests.
Set `LINUX_CLOCK_HZ` when rebuilding for a different clock.

In the C33 guest, `cat /proc/cpuinfo` shows the core and timer rates
separately. The MMU kernel on a 190 MHz core reports the following
fields, with every instruction of the extended core on the `features`
line.

```text
machine         : C33 on AMD Kria KV260
cpu model       : C33 extended
MMU             : Sv32
features        : align1 align2 align3 fill.w copy.w copyu.w blend565 addsat.b divremu.w fadd.s fsub.s fmul.s fdiv.s fcmp.s itof.s ftoi.s fadd.d fsub.d fmul.d fdiv.d fcmp.d itof.d utof.d ftoi.d ftou.d fcvt.d.s fcvt.s.d pack565 crc32 copy565 clz.w ctz.w
clock           : 190.00 MHz
timer clock     : 60.00 MHz
BogoMIPS        : 120.00
```

`clock` is the nominal core rate. The ARM daemon and Verilator read
register `0x0048` and fill in `/cpus/cpu@0/clock-frequency` in the guest
device tree before boot. With an older loader or tree the new kernel
prints `unknown` for a missing or zero rate. The software emulator
reports its modeled CPU rate from the clock management unit.

`timer clock` comes from the Linux timer driver. The emulated S1C33E07
clock management unit selects 48 MHz divided by eight and multiplied by
ten. The FPGA enables the timers at that 60 MHz rate. At 190 MHz the
fractional divider gives them six ticks per 19 core cycles. Channels 0
and 5 form the 32-bit counter used for elapsed time and delays.
Delay calibration counts those ticks, so `BogoMIPS` stays at 120.00
when the core clock changes. The ARM real-time clock supplies the date
and time at boot.

To check both clocks, the active clocksource and the MMU mode, pass
the expected CPU frequency in Hz to `tools/cpuinfo-test.py`. It accepts
`guest-run.py` options and boots a temporary disk. Use a matching MMU
kernel and device tree in `linux/artifacts/kv260-mmu`, or supply them
with `--kernel` and `--dtb`.

```sh
make -C emulator wremu-kv260
python3 kv260/tools/cpuinfo-test.py 60000000
make -C kv260 linux-test
python3 kv260/tools/cpuinfo-test.py 175000000 --emulator kv260/build/linux-test --ram 256
```

Pass `0` for the expected frequency when testing a legacy tree without
the CPU node. The test still expects the timer to run at 60 MHz.

### Device map

| Address | Device | Interrupt |
| --- | --- | --- |
| `0x00400000` | virtio-mmio block | port input 0, vector 16 |
| `0x00401000` | virtio-mmio network | port input 1, vector 17 |
| `0x00402000` | virtio-mmio keyboard | port input 2, vector 18 |
| `0x00403000` | virtio-mmio mouse or absolute pointer | key input 1, vector 21 |
| `0x00404000` | virtio-mmio RNG | port input 3, vector 19 |
| `0x00410000` | power register: `0x5555` off, `0x7777` restart | |
| `0x00411000` | Goldfish clock | key input 0, vector 20 (alarm inactive) |
| `0x00c00100` | [SMP control, secondary entry points and timers](SMP.md#boot-and-interrupts) | per-CPU vectors 240 and 241 |
| `0x10000000` | guest RAM in the DDR4, 16 MiB to 3 GiB | |
| top − 4 MiB (−6 MiB with `-H`) | device tree, placed by the loader | |
| top − 2 MiB (−4 MiB with `-H`) | RGB565 framebuffer, 1024×768 (1920×1080 with `-H`) | |

The loader places the kernel's segments at their physical addresses and the
device tree 2 MiB below the framebuffer, sets the tree's memory node
to the guest RAM and places the framebuffer at the top of RAM, then
starts the core at the entry point with
`0xd00dfeed` in `%r6` and the tree's address in `%r7`
(`linux/overlay/Documentation/arch/c33/booting.rst`). The initramfs mounts
the `root=` device from the tree's command line, `/dev/vda`.

The RNG returns fresh bytes from the host's
[`getentropy`](https://man7.org/linux/man-pages/man3/getentropy.3.html)
for each request. The kernel's virtio-rng driver supplies them to Linux.
The host must be trusted to supply randomness. A failed request signals
that the device needs a reset. The image doesn't contain a fixed seed.
Use the matching device tree, kernel and daemon to enable this on the
board. The existing FPGA interrupt register already carries port input 3.

On an image without a saved seed, the first `fc-list | cksum` took
2,846 ms with the old tree and 286 ms with the RNG in the tree. Both
second calls took about 48 ms. These are guest times on the same kernel
in Verilator at 140 MHz. All four results were `2151257720 280`.
Systems with a seed saved by `seedrng` can already avoid the initial wait.
`make -C kv260 test-rng` checks descriptor handling and device errors.

### Network checksums

C33 Linux owns the sockets, TCP and IP. On the board, the ARM virtio-net
device offers to finish outgoing checksums (`VIRTIO_NET_F_CSUM`) and verify
incoming TCP and UDP over IPv4 and IPv6 (`VIRTIO_NET_F_GUEST_CSUM`).
The device works on the bytes it already copies between TAP and guest RAM.
It marks a received packet `DATA_VALID` only after checking its transport
checksum. C33 Linux handles fragments, IP options, IPv6 extension headers
and packets the device couldn't verify. Guests can decline either feature.
This change doesn't need a new kernel, device tree or FPGA build.

`make -C kv260 test-net` exercises both directions through split queues.
To time the MMU image in wremu, first build the
[copy-bench timer](../linux/musl/bench/README.md). From the repository root,
run the following commands.

```sh
make -C emulator wremu-kv260
python3 kv260/tools/net-bench.py --bench kv260/build/copy/bench --bytes 1048579
```

With an [SMP kernel](SMP.md#build-and-run), add `--cpus 4 --ram 3072`
and pass the kernel, DTB and console disk with `--kernel`, `--dtb` and
`--disk`. The guest checks that all four CPUs are online before it
brings up the interface.

The test boots a temporary copy, uses slirp to reach a loopback HTTP
server and runs BusyBox wget in the guest. Each GET writes a file to
tmpfs. The POST sends it back for a byte comparison. These are median
guest milliseconds for five pairs after one warmup, including process
startup and file access, on a console image with simulated time (`-c`).
They measure C33 work in the emulator and exclude ARM and FPGA timing.

| Transfer | Guest checksums | Device checksums |
| --- | ---: | ---: |
| GET 262,147 bytes | 108.6 | 91.7 |
| POST 262,147 bytes | 149.2 | 129.1 |
| GET 1,048,579 bytes | 293.9 | 225.3 |
| POST 1,048,579 bytes | 448.4 | 371.7 |

### TCP segmentation on Linux TAP

With `-t TAP`, `c33-linuxd` and the Linux build of `wremu-kv260` request
the 12-byte virtio header on TAP. C33 Linux can send a group of TCP
segments through one descriptor chain. The host kernel can also send
an aggregate to the guest. The host and guest negotiate these features
separately for IPv4 and IPv6. The network stack in C33 Linux still owns
the connections, including retransmission and congestion control.

Use `-T TAP` for ordinary Ethernet frames with the checksum support above.
This is also the fallback if the interface can't use virtio headers. If
the kernel declines receive offloads, transmitted packets can still use
segmentation. On shutdown, both programs report packet counts and how
many were larger than a standard Ethernet frame.

To compare the two modes without touching the board network, build
`wremu-kv260` and the timer on Linux. Run the following in a fresh private
network namespace with `unshare -Urn sh` from the repository root.
The namespace needs access to `/dev/net/tun`. The host side of the test
binds only to the TAP's private address.

```sh
ip link set lo up
ip tuntap add dev c33test mode tap
ip addr add 10.0.2.2/24 dev c33test
ip link set c33test up
ip -6 addr add fd00:33::2/64 dev c33test nodad
benchmark_c33_tap() {
    python3 kv260/tools/net-bench.py --bench kv260/build/copy/bench "$@"
}
benchmark_c33_tap --plain-tap c33test --bytes 1048579
benchmark_c33_tap --tap c33test --require-large --bytes 1048579
benchmark_c33_tap --plain-tap c33test --ipv6 --runs 3
benchmark_c33_tap --tap c33test --ipv6 --require-large --runs 3
```

The following medians use the same console image in the emulator on
arm64 Linux. Times include wget and tmpfs. RX and TX count all packets
seen by TAP during the run, including the warmup and acknowledgements.
IPv4 ran five timed pairs of 1,048,579 bytes and IPv6 ran three of
262,147 bytes. All bodies matched. These timings exclude the physical
network, FPGA and the ARM's guest memory window.

| Protocol | TAP | GET (ms) | POST (ms) | RX | TX |
| --- | --- | ---: | ---: | ---: | ---: |
| IPv4 | Plain | 219.6 | 323.4 | 6,170 | 5,101 |
| IPv4 | Virtio headers | 151.3 | 231.2 | 498 | 546 |
| IPv6 | Plain | 89.2 | 116.5 | 1,135 | 879 |
| IPv6 | Virtio headers | 74.8 | 96.5 | 141 | 136 |

## Code

- `virtio/`: the virtio-mmio transport, split virtqueues, and the block,
  network, input and entropy devices. Guest memory is reached through copy
  callbacks, so the emulator, the RTL testbench and the ARM-side daemon run
  the same code.
- `../emulator/src/kv260.c`: `wremu-kv260`, the machine in the emulator,
  with libslirp for the network (`make -C emulator wremu-kv260`).
- `rtl/kv260_c33_linux.sv`, `sim/linux_test.cpp`: the machine in the
  fabric and the Verilator testbench (see "The fabric" below).
- `host/c33linux.c`: the loader shared by the testbench and the daemon.
- `host/goldfish-rtc.h` supplies the host wall clock at boot in the
  emulator, Verilator and the ARM daemon. Xlib uses file modification
  times to decide whether it can reuse the compiled Compose table.
  The simulated CPU timers still count fabric clocks.
  The kernel sets the system time from it at boot.
- `arm/c33-linuxd.c`: the ARM-side daemon on the board.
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

The MMU kernel includes simpledrm. Its framebuffer node points at
reserved DDR through `memory-region`, so the driver can use the kernel's
RAM copy routines to update the display. The reservation keeps `no-map`
to avoid a second linear mapping. The loader also accepts older trees
with an explicit `reg` on the display node. The kernel without an MMU
runs without a display driver.

## The extended core

`wremu-kv260 -x` runs the extended C33 of `MMU.md`: user and supervisor
modes, Sv32 page tables, page faults and `ll.w`/`sc.w`. A kernel built with
`linux/kv260-mmu.config` on top of `linux/kv260.config` runs on it with an
MMU and does not boot on a C33 PE. The kernel is linked at `0x80000000`
and loaded at `0x10040000`, so the loader and the device tree are the same
as for the no-MMU kernel. Existing FDPIC binaries run unchanged: the TLS
word at `0xfbc`, the signal return trampoline and the `psrclr 4` atomic
sequences are provided by the kernel (`MMU.md`, section 9).

```sh
# In the build VM, with the compiler of linux/toolchain-mmu.sh: the kernel
# into linux/artifacts/kv260-mmu, in a separate build directory, and mmutest.
C33_TOOLCHAIN_WORK=$HOME/wr-linux/toolchain-mmu \
WR_ARTIFACTS=$PWD/linux/artifacts/kv260-mmu \
WR_LINUX_BUILD=$HOME/wr-linux/linux-build-mmu \
WR_LINUX_CONFIG_FRAGMENT="$PWD/linux/kv260.config $PWD/linux/kv260-mmu.config" \
	./linux/build.sh
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -pthread -o linux/artifacts/kv260-mmu/mmutest \
	kv260/tools/mmutest.c

# On the host.
emulator/wremu-kv260 -x -k linux/artifacts/kv260-mmu/vmlinux \
	-d linux/artifacts/kv260-mmu/kv260.dtb -b root.img
kv260/tools/mmu-test.py --disk root.img
```

`tools/mmu-test.py` installs `mmutest` and `linux/cc-tests/` in a copy of
the image with `debugfs` and boots the copy with `-x`. It passes when all
101 checks pass, TinyCC and PCC build and run every compiler test, and the
guest powers off. The checks cover user mode and the interrupt flag after
signal return and ptrace, user copies that fault part way, page
protection, unaligned loads and stores across lines and pages, demand paging, copy-on-write after `fork`, per-process TLS,
every emulated atomic sequence, and four threads contending for a
counter and a mutex. `make -C emulator test-mmu` tests the
emulator's MMU alone.

### The ELF system

The MMU kernel also runs programs of the C33 Linux ELF ABI
(`host-tools/toolchain-c33/gcc/ABI.md`): position-independent executables
and shared libraries, `%tp` for the thread pointer and `ll.w`/`sc.w`
atomics. `linux/toolchain-mmu.sh` builds that ABI's GCC, binutils and musl
as `c33mmu-linux-musl-`. Buildroot builds a root image with it from the
WikiReader defconfig and `linux/buildroot/kv260-mmu.fragment`. Every
program is a PIE with full RELRO, loaded by `/lib/ld-musl-c33mmu.so.1`.
TinyCC, PCC and gdbserver are left out: the two compilers generate FDPIC
code only, and the toolchain script does not build gdbserver.

```sh
# In the build VM: the toolchain, the root image as
# linux/artifacts/kv260-mmu/linux.img, and the X test programs.
./linux/toolchain-mmu.sh
WR_BUILDROOT_BUILD=$HOME/wr-linux/kv260/buildroot-build-mmu \
C33_TOOLCHAIN_WORK=$HOME/wr-linux/toolchain-mmu \
WR_BUILDROOT_FRAGMENT=$PWD/linux/buildroot/kv260-mmu.fragment \
WR_ARTIFACTS=$PWD/linux/artifacts/kv260-mmu ./linux/buildroot/build.sh
C33_LINUX_TARGET=c33mmu-linux-musl C33_TOOLCHAIN_WORK=$HOME/wr-linux/toolchain-mmu \
WR_BUILDROOT_BUILD=$HOME/wr-linux/kv260/buildroot-build-mmu \
WR_ARTIFACTS=$PWD/linux/artifacts/kv260-mmu ./linux/x11/build.sh

# The musl regression programs and mmutest, for this ABI.
C33_LINUX_TARGET=c33mmu-linux-musl C33_TOOLCHAIN_WORK=$HOME/wr-linux/toolchain-mmu \
WR_MUSL_BUILD=$HOME/wr-linux/toolchain-mmu/musl-build \
WR_ARTIFACTS=$PWD/linux/artifacts/kv260-mmu/musl-tests ./linux/musl/tests.sh
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -pthread \
	-o linux/artifacts/kv260-mmu/mmutest-elf kv260/tools/mmutest.c

# On the host.
A=linux/artifacts/kv260-mmu
kv260/tools/mmu-test.py --disk $A/linux.img --mmutest $A/mmutest-elf \
	--musl-tests $A/musl-tests --no-compilers
kv260/tools/x11-test.py
```

With `--musl-tests`, `tools/mmu-test.py` also writes the programs of
`linux/musl/tests.sh` and `linux/card/bin/t` to `/mnt/sd` and runs them
in the order of `linux/app-test.py` on the WikiReader: relocations,
`$ORIGIN`, large exec stacks, `/dev/mem`, `glob`, time64, malloc,
breakpoints, the system call ABI, signals, then NPTL and native TLS,
pthreads, atomics, IPC, C++ exceptions through shared libraries and
strace. `--no-compilers` leaves out the TinyCC and PCC tests. Built
without `__FDPIC__`, three programs check what the ELF ABI and the MMU
provide instead: in mmutest, atomic faults at the load-linked or
store-conditional instruction; in
the exec-stack test, a stack that grows on demand; in the `/dev/mem`
test, a second mapping of the page's frame from `/proc/self/pagemap`.

### Testing guest RAM

`wremu-kv260 -m MIB` sets the size of simulated DDR, the boot tree's
memory range and location, and the framebuffer. Without `-m` it keeps
the original 2 GiB machine and the memory ranges in the supplied tree.
The test runners pass `--ram MIB` through to either simulator. Use
`--core-time` with `guest-run.py` for timing comparisons in wremu so
the guest's timers count simulated clocks. The board driver sets the
size on hardware.

The MMU kernel uses the first 1,792 MiB for its direct map. With
`CONFIG_HIGHMEM`, user pages and the page cache can also use the rest.
Each process still has a 2 GiB virtual address space. The kernel,
page metadata, framebuffer and boot tree account for the difference
between assigned RAM and `MemTotal`.

`tools/ram-test.c` takes the expected guest size and the amount to test
in MiB. Run it as root on an idle guest. It checks the device tree and
Linux memory totals, then keeps unique patterns resident in several
processes at once. It checks physical frame numbers via pagemap and
reads back the first and last word of each 4 KiB page. It reads the
reserved framebuffer range from the guest device tree, so the same
checks work at 1024×768 and 1920×1080. The test leaves space for the
kernel and refuses to run if free memory is tight.

`--mixed-tmpfs` checks a different path. It writes an unlinked file in
32 MiB shared mappings, checks the location of every page, remaps the
file and verifies the data. It also checks that `pread` and `pwrite`
agree with the mappings. It requires a tmpfs on `/tmp` and fails if
the file doesn't exercise both memory zones.

```sh
# Build with the ELF toolchain in the build VM.
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -o linux/artifacts/kv260-mmu/ram-test \
    kv260/tools/ram-test.c

# On the host, use the HIGHMEM kernel and a copy of the console image.
make -C emulator wremu-kv260
A=linux/artifacts/kv260-mmu
python3 kv260/tools/guest-run.py --disk "$A/linux.img" --ram 3072 \
    --kernel "$A/vmlinux" --dtb "$A/kv260.dtb" \
    --install "$A/ram-test:/ram-test" --fast-poweroff --timeout 1800 \
    '/ram-test 3072 1152 --mixed-tmpfs' \
    '/ram-test 3072 2944'
```

With the ELF image, the software emulator passed a 1,920 MiB test
at 2 GiB and a 2,944 MiB test at 3 GiB. The latter held 753,664
pages across eight processes. The KV260 passed the same 2,944 MiB
test at 190 MHz.

#### File copies with high memory

Every access to a highmem file page from the kernel needs a temporary
mapping. With patch 0053, file cache and tmpfs allocations of one page
first try directly mapped memory while over half the normal zone is free.
That attempt skips reclaim and emergency reserves. The usual allocator
can still use high memory. Anonymous pages continue to prefer high
memory. On the board the 1,152 MiB tmpfs test used 224,104 low pages
and 70,808 high pages.

For `linux/musl/bench/copy-bench.c --usercopy`, the 3 GiB fabric model
counted 41,541 page-table walks before this change and 4,625 after.
Clocks for the command fell from 10,691,711 to 10,056,906. On the
190 MHz board we booted the original 3 GiB kernel, the revised kernel
twice and the original kernel again on copies of the same disk. Each
boot ran the benchmark three times. These are median batch times for
`/tmp` on tmpfs, in microseconds.

| Operation | Original 3 GiB | Revised 3 GiB |
| --- | ---: | ---: |
| 8 aligned writes of 4 KiB | 173.8 | 156.3 |
| 8 aligned reads of 4 KiB | 142.3 | 119.1 |
| 256 writes of 128 B from user offset 1 | 4,022 | 3,577 |
| 256 reads of 128 B to user offset 1 | 3,213 | 2,829 |

In the same runs, 32 aligned 4 KiB `memcpy` calls took 117.6 and
117.2 microseconds. Direct disk I/O bypasses the page cache. Its batch
times ranged from 0.2% to 2.2% higher over two runs of each kernel.

### FR8 desktop on the KV260

The 190 MHz bitstream from `2695f3ec` ran on the board with 3 GiB,
the X11 image through `a4576e25`, the musl loader from `5ea091c1`
and the ARM daemon built on the board from `0539383e`. The service
used direct 1024×768 RGB565 scanout at 60 Hz, and gears used a libGL
with single-precision instructions. The display, CPU clock and RAM
size were the same on the previous OC8 desktop.

| Installed desktop | OC8 | FR8 |
| --- | ---: | ---: |
| Gears, 400×400, 48 frames | 10.471 FPS | 37.169 FPS |
| Dillo first content, 480 comments | 1.211 s | 1.052 s |
| Dillo last visible update | 5.995 s | 5.090 s |
| Dillo Page Down | 36.94 ms | 33.41 ms |
| Dillo wheel down | 20.89 ms | 19.58 ms |

These compare whole systems. Gears matched the four reference color
and depth pairs on both. Dillo used a warm launch with a local page
from `linux/x11/browser-page.py 480`. Each scroll time is the median
of three events. The FR8 first launch, which also started Dillo's file
helper, took 1.506 s to first content and 5.499 s to the last visible
update. The tests don't include network delay or panel refresh.

The board also ran all nine workloads in `desktop-bench.py` on a
temporary image with 32 comments and 48 Gears frames. The 125 Hz
Dillo drag delivered 100 position updates in the XTEST run. The last
arrived 4.78 ms after release and the viewport matched on return.
The 300-line xterm test took 104–111 ms for plain text and 141–143 ms
for colored text. Gears ran at 37.720 FPS before Fluxbox started.
The separate MMU run passed all 71 checks and the musl suite. All
three disposable boots, including the copy benchmarks, ended with
zero AXI errors.

With the new hardware and binaries fixed, swapping just the loader
reduced the sum of the seven [startup tests](../linux/musl/bench/README.md#process-startup)
from 204.49 to 185.56 ms. Each program ran once to warm up and four
times for measurement per loader in old, new, new, old order. This
measures process startup and exit. Dillo runs with `--version`.

The median of three 1 MiB `memcpy` runs was 1.189 ms. A 1024×768
pixmap took 2.291 ms to copy to scanout. The installed desktop also
passed six 1 MiB round trips to the ARM over the private TAP. With
`net-bench.py`'s handler and payload, the five runs after warmup took
a median of 41.64 ms to download and 66.09 ms to upload, including
BusyBox `wget` startup and tmpfs access. The server checked every byte.
These times exclude Ethernet. During eight `fdatasync` calls on the
guest root disk, `disk-wake` saw 35 timer wakeups, with a longest
gap of 11.09 ms for a 10 ms timeout.

### X11 tests

`tools/x11-test.py` runs the X test of `linux/x11/run.py` on that image
with `-x`: Xorg's modesetting driver on simpledrm at 1024x768 and 16 bits
a pixel, with libinput on the virtio keyboard and mouse. It passes when
xterm runs on a PTY beside xeyes with the 5x8 glyphs drawn, the
session's processes exit with it, the default desktop starts, "touch /k"
typed on the virtio keyboard reaches the desktop's xterm, xeyes' pupils
follow the virtio mouse, the screenshot matches the blue gradient at
five heights along the left edge, and the guest powers off. Both `wremu-kv260`
and `linux-test` take input events and screenshot requests through a
FIFO with `-i`. The last frame is saved as
`linux/artifacts/kv260-mmu/x11-screen.ppm` by default.

You can also give `tools/guest-run.py` a FIFO with `--control PATH`.
The simulators take one command per line. Send `k TYPE CODE VALUE`
or `m TYPE CODE VALUE` for a keyboard or mouse event, including a
final `0 0 0` event on that device to end each report. Use `s FILE`
for a screenshot and `d USEC` to delay all following commands. Queue
a whole sequence together. Each delay starts at the preceding deadline
so a late poll doesn't stretch the sequence. Delays use simulated
time in `linux-test` and in `wremu-kv260 -c`, and host monotonic time
in the real-time emulator. Run `make test-control` here to exercise
split writes, buffered commands and late polls.

Add `--compose` to check the installed keymap and the local UTF-8
input method. The test sends key events to its own unmapped window,
verifies ASCII, é, © and an em dash followed by an ordinary letter,
and reports how long it took to open the input method. On a running
desktop, run `LANG=C.UTF-8 DISPLAY=:0 ./compose-check` from the test
directory.

To include the RTL caches and the ARM window, run the same test on
the Verilated machine. The host reads the screenshot through the
window, just as the display path does. `--write-through` also mirrors
the framebuffer to the modelled PS DDR.

```sh
make -C kv260 linux-test
kv260/tools/x11-test.py --emulator kv260/build/linux-test --core-time \
    --ram 256 --write-through --timeout 12600
```

To measure the installed applications together, build the X11 tests
with `linux/x11/build.sh`. Run the following from the project root.
The driver modifies a disposable copy of the system image. It requires
direct scanout and passes `guest-run.py` options through to the machine.

```sh
kv260/tools/desktop-bench.py --core-time --ram 256
kv260/tools/desktop-bench.py --emulator kv260/build/linux-test --core-time \
    --ram 256 --mapped --write-through --timeout 32000 --only paint --only gears
kv260/tools/desktop-bench.py --core-time --only browser-drag --comments 32
kv260/tools/desktop-bench.py --core-time --only gallery
kv260/tools/desktop-bench.py --core-time --only terminal
kv260/tools/desktop-bench.py --core-time --virtio-mouse --only drag --only browser-drag
kv260/tools/desktop-bench.py --core-time --hd --virtio-mouse --only browser-drag
```

The default is 1024×768. Add `--hd` to either `desktop-bench.py` or
`guest-run.py` to match the board's 1920×1080 RGB565 desktop. Both
the emulator and the Linux RTL simulator accept this as `-H`. It reserves
4 MiB at the top of guest RAM and moves the device tree below it.
Rebuild the X11 tests for either resolution with `linux/x11/build.sh`.
The HD desktop benchmark checks Xorg's 3840-byte stride and, for managed
windows, the pixels of the full-size Fluxbox background.

With `--only paint`, the client checks Pixman glyphs and window copies,
Xorg Render, Xft and shared images. `--only clip` exercises window moves
and fills with shaped clipping regions. `--only gears` checks four color
and depth hashes before timing 12 frames by default. These and the
terminal test run before the window manager. The other tests wait for
the normal desktop and check the blue RGB565 background. `drag` moves
a test window, `browser` scrolls a local discussion, `typing` edits the
address bar and `browser-drag` moves a loaded browser out and back.
`gallery` scrolls the same 110 RGB images at four widths and checks
the pixels after Home. Omit `--only` to run all nine workloads.
The report keeps the first load of each browser process separate.
It reports client and server CPU times alongside elapsed paint time.
Keep tests in the same order when comparing runs. The font, page
and filesystem caches survive between tests.

In the 190 MHz RTL model with 256 MiB of scattered RAM and write-through
scanout, the rebuilt desktop image ran `--only paint --only clip --only gears`
in 970,393,214 clocks including boot and shutdown. Xorg used 253 µs for
the 96-glyph test and the Xft client used 23 µs for 50 glyphs. With
backing store requested, Xorg used a median of 2.26 ms per move over
a shaped sibling and 1.53 ms underneath it. The 400×400 renderer drew
12 frames in 320 ms after all four poses matched.
The emulator reports a 60 MHz CPU and has a different instruction and
memory timing model. Keep its results separate from RTL and board runs.

With `--only terminal`, the normal xterm launcher runs `term-bench` on
its PTY in an 88×30 window. The program writes 300 lines of simulated
compiler output, then repeats with bold colored text. A 48-line test
waits for each scroll after the first screen fills. Each test runs
twice and checks that the rows above the marker have matching pixels.
An additional test compares continuous and split text, including a
1,157-character line, character repeats, DEC graphics and UTF-8.

The timer starts before writing to the PTY. A cursor position report
confirms that xterm parsed the last row. The timer stops after an X
readback sees the marker change color there. Full image checks run
outside this interval. The test also measures Xorg CPU time. It uses
the KV260 RGB565 palette and six-pixel terminal border in
`/etc/X11/Xresources`.

When xterm is already printing a narrow run, it copies the middle
printable ASCII characters from the input buffer together. The parser
still handles the ends, controls, UTF-8 and changes of character set.
On scroll, xterm copies the saved line one array at a time, including
any columns hidden by shrinking the window.

In two passes on the 190 MHz RTL model, changing only xterm cut the
300-line plain text test from 173–181 to 108–115 ms and the colored
test from 206 to 144–146 ms. Waiting for each scroll reduced the
benefit. The 48-line test went from 156–163 to 148–149 ms. All four
pixel hashes matched across builds. These runs used the same Xft
library, before its positioned glyph change.

The C33 MMU build of `linux/x11/build.sh` also produces `tile-bench`.
Run it on a 16-bit display, or install it as `/tile` with
`guest-run.py` on a console image and run `startx /tile`. It fills a
1024×768 pixmap with a 4×4 tile, the size of Xorg's root weave.
Each timed fill includes `XSync`. The program reports the best of three
fills after a warmup, then checks pixels, rotated origins and untouched
borders outside the timed interval.

In the 190 MHz RTL model, changing Xorg to repeat two words per
scanline cut this fill from 96.421 ms to 5.479 ms. Xorg still uses
the general blit path for partial words, masked writes and other
raster operations. The [board measurements](../linux/musl/bench/README.md#kv260-hardware)
include the other changes since 140 MHz.

To time Dillo on repeatable content, make a local discussion page on the
build host and copy it and the C33 MMU test binaries into `/tmp` on
the guest. The page uses inline styles and local links. The argument is
the number of comments.

```sh
python3 linux/x11/browser-page.py 160 > page.html
python3 linux/x11/browser-page.py 32 > short.html
python3 linux/x11/browser-page.py --layout 48 > layout.html
python3 linux/x11/browser-page.py --words 60 > words.html
python3 linux/x11/browser-page.py --gallery 22 > gallery.html
```

Run these on the guest with the normal desktop up, other browsers
closed and the mouse and keyboard idle.

```sh
/tmp/pix-bench
DISPLAY=:0 /tmp/width-bench
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/page.html "$(pidof Xorg)" --discussion
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/short.html "$(pidof Xorg)" --scroll
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/short.html "$(pidof Xorg)" --typing
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/short.html "$(pidof Xorg)" --drag /tmp/drag-bench
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/layout.html "$(pidof Xorg)" --reflow
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/words.html "$(pidof Xorg)" --reflow
DISPLAY=:0 /tmp/browser-bench /usr/bin/dillo file:///tmp/gallery.html "$(pidof Xorg)" --gallery
```

`browser-bench` launches its own Dillo and uses XTEST to drive it.
The scrolling tests check that scrolling changes the page and that
repeated visits to each position give identical RGB565 pixels. The page
hash excludes the window frame, toolbar, progress bar and scrollbar.
Compare the hashes across builds at the **same window size and fonts**.

`paint` ends at the last X damage notification and the following
`XSync`. The test waits for activity to settle before sampling the
Dillo and Xorg CPU clocks. Their totals include that extra interval
and can exceed `paint` even on a single core. The wait is at least
450 ms on launch, 13 ms for repeated scrolls and typing, and 170 ms
for the other actions. The pixel checks follow both measurements.

`--drag` waits for the discussion header and the load's quiet period,
then runs `drag-bench --dillo --trace` at 60 and 125 Hz. Both moves must
reach their targets and the page pixels must match the original view
after the return. Position notifications measure window manager progress.
They don't count frames shown on the monitor.

For repeated measurements `--scroll` sends 70 Page Down and Home
pairs and 24 wheel pairs. It waits for 13 ms of quiet after each
action and hashes a 44-row strip at y = 110 to limit time spent
reading pixels between events. Use the ordinary modes for a more
thorough check of the entire viewport.

`--typing` focuses the location field with Ctrl+L and replaces its
contents with `n`. It types `x` and presses Backspace 32 times each.
It checks the top 96 rows for repeatable changes and verifies that
the page pixels match the original. It doesn't submit the text.

The layout page uses floats, tables, changes in font size, soft
hyphens and different alignments. `--reflow` alternates widths of
400, 703, 581 and 858 pixels at a height of 548. It checks the actual
window size, pages down three times and verifies that Home restores
each view. Use a page long enough for all three steps at every width.

The words page mixes printable ASCII with HTML entities, literal
less-than signs, inline tags, preformatted text and several scripts.
Compare the pixel hashes across browser builds with the same fonts.
The hashes test for rendering changes, including where the installed
font lacks a glyph.

The gallery repeats an inline 93×79 RGB gradient at three sizes. Its
red and blue channels add up to 252. `--gallery` runs the reflow test
and samples that sum with room for RGB565 dithering. This catches
missing images even when the alternate text scrolls normally.

Dillo keeps small opaque images in Xorg pixmaps through FLTK. The
pixmaps hold up to 65,536 pixels each, with a combined limit of
1,048,576 pixels and 256 images. A change to the source, scaled
buffer or tiled background drops its cached copy. While decoding,
the browser can keep drawing one row at a time. On the next redraw
the pixmap saves both the RGB565 conversion and the upload to Xorg.

In the 60 MHz emulator with clean builds on either side of Dillo
patch 0020, the three Page Downs at width 703 took 208–221 ms
before the change and 54–59 ms across two runs afterward. The
earlier build changed its dither pattern on Home at that width.
Both new runs restored every view, with matching hashes for all
21 samples including the initial load. Rebuild all of Dillo after
applying this patch because the image buffer object has grown.

In the 190 MHz RTL model, median paint time for three Page Downs
fell from 42.89 to 12.93 ms at width 400, and from 50.04 to 17.74 ms
at width 703. The old build failed the pixel check on Home at 703,
so its run ended there. The cached build took 14.63 and 19.00 ms at
widths 581 and 858. It restored the original pixels at all four widths
and matched all 21 hashes from the emulator. The initial load changed
little, from 2.03 to 1.99 s.

A separate test in the 190 MHz RTL model drew the same 192×192 RGB
image into an X drawable. The first draw including `XSync` rose from
9.18 to 10.28 ms. The next 22 draws with one final `XSync` averaged
7.90 ms each before caching and 0.31 ms each with caching. The final
pixels matched the first draw in both builds. Each also passed 289
checks of the image buffer, including updates after scaling and tiling.

With `--discussion` the test samples one column after each damage
notification until it sees the page's blue header. `first-content`
measures the time from launching Dillo through that readback. After
scrolling it also jumps to End, checks for the green footer and returns
Home. Use `--during-load` instead to send Page Down 100 ms after seeing
the header. `early-page-down` measures how long it takes for the header
to scroll out of view. The test checks that the resulting page matches
Page Down after loading. Both options expect a long `browser-page.py`
page and the KV260 desktop's default geometry. Omit the option for
other local HTML files.

`paint` measures elapsed time to the last XSync after an XDamage
notification on the client window. This includes the round trip to
Xorg and excludes physical input and monitor scanout. The test waits
for activity to settle before reading pixels. `cpu` and `xorg` are
process CPU times through that wait, including any other work in Xorg.
On load, Dillo can keep working below the viewport after the last
visible change. The elapsed and CPU times can therefore diverge.

We ran the original and updated Dillo on the same 190 MHz board with
branch history, the updated FLTK and Pixman libraries and direct scanout.
Each cell gives the original and updated measurements, in that order.
Scroll times are medians of three events after loading. The generated
pages keep network and server latency out of this comparison.

| Comments | First content (s) | Last visible update (s) | Page Down (ms) | Wheel down (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 160 | 5.62 → 1.45 | 5.73 → 4.09 | 142 → 68 | 39 → 32 |
| 480 | 9.47 → 1.46 | 12.09 → 10.00 | 195 → 69 | 51 → 33 |

The new browser uses FLTK double buffering, combines runs of plain
words, skips unnecessary break searches and uses link-time optimization.
The parser gives FLTK a chance to draw after about 8 KiB of decoded
HTML. After two short batches, it handles up to 48 KiB at a time,
checking for input about every KiB between complete tokens. In separate
`--during-load` runs the first Page Down took 141 and 153 ms. Its
pixels matched the settled page in both cases. A long token or a layout
pass can still keep the event loop busy.

On the 190 MHz board with 64-entry data micro-TLBs we tested the
[shared division routines](../host-tools/toolchain-c33/README.md#integer-division-on-the-extended-linux-core)
with the same Dillo binary. They cut the last visible update on the
480-comment page from 6.71–6.72 s to 6.56–6.60 s. They had little
effect on the first visible header or scrolling.

Next we kept that library and changed Dillo. Line layout reuses the
current word when measuring the line and checks for a forced break
before consulting the previous line. The tokenizer recognizes ordinary
ASCII runs while scanning for whitespace and tags. Two warm launches
each, in old, new, new, old order, took 6.60, 6.22, 6.23 and 6.56 s
to the last visible update. The new runs showed the header at 1.23
and 1.21 s. Median Page Down took 40.6 ms in both runs. The separate
`--during-load` check on 160 comments scrolled the header out of view
in 87 ms. Both browsers produced the same hashes on the discussion,
layout and words pages.

The next Dillo patch reuses the current word's measurements when
searching for a line break. If the float manager has neither left
nor right floats, Dillo can skip measuring a tentative height and
looking for floats on that line. In wremu with `-c`, Dillo's CPU
time on the 480-comment page went from 20.22 to 18.68 simulated
seconds. These times come from wremu's 60 MHz model. The 190 MHz
board timings above use the previous browser. The comparison
covered 404 viewport samples, including early scrolling, reflow,
floats and hyphenation. All hashes matched across builds.

Dillo also skips unrelated quoted attribute values with a bounded
search and appends ordinary value bytes in runs. In a separate wremu
comparison, CPU time went from 7.88 to 7.48 simulated seconds on the
160-comment page and from 18.69 to 18.15 on the 480-comment page.
The 480-comment first paint stayed at 4.86–4.87 seconds. The changed
parser matched the earlier viewport hashes on both discussion pages
and all eight layout cases.

Patches 0018 and 0019 pass the current word through more of the
layout code and use one scan of the tag to rule out absent common
attributes. The full parser still checks possible matches. On a
later desktop build in the 60 MHz emulator, two warm launches per
browser gave these Dillo CPU times. The first header still appeared
in 4.30–4.34 s. On the long page the last visible update moved from
20.50–20.64 to 19.91–20.01 s. All viewport hashes matched on both
pages, including scrolling and returning to the top.

| Comments | Before (s) | With both patches (s) |
| --- | ---: | ---: |
| 160 | 7.281, 7.294 | 7.084, 7.080 |
| 480 | 17.821, 17.794 | 17.205, 17.221 |

Xorg uses a full-window copy to implement the Double Buffer Extension's
`XdbeCopied` swap. FLTK now keeps an offscreen pixmap on C33 MMU Linux
so it can present only the damaged area. Dillo still draws into a back
buffer. On the same board, switching only FLTK gave these median times
per action in two runs of each mode and build with the 32-comment page.

| Action | Full-window swap | Pixmap |
| --- | ---: | ---: |
| Type a character | 12.59–12.89 ms | 4.07–4.19 ms |
| Backspace | 12.40–12.82 ms | 4.04–4.30 ms |
| Page Down | 39.79–40.13 ms | 38.35–38.55 ms |
| Wheel down | 23.21–23.69 ms | 22.24–22.30 ms |

`pix-bench` checks the solid source, A8 mask and RGB565 or BGR565
destination used for antialiased text. It compares 3,801,600 pixels
against a per-channel reference, including clipped and untouched
pixels, then times the same mask over flat and varied backgrounds.
The timed loop includes restoring the background before each draw.
It also checks 16- and 32-bit solid fills at different starting offsets,
widths and row alignments before timing a 1024×768 fill.

For a shorter RTL comparison, `pix-bench --glyphs` runs just the
24-glyph tests at pitches of 10, 8 and 6 pixels and the clipping cases.
It checks the pixels against the scalar reference before timing the
repeated draws. Run the full program for mask alignment, image lifetime
and fill coverage.

`pix-bench --kerned` checks ten more runs. When adjacent glyphs share
one or two columns, Pixman can blend directly if the nonzero mask
pixels are disjoint. C33 caches two bits per row at each edge of a
small A8 glyph, at a cost of eight bytes per cached glyph. It still
adds the masks with saturation when both glyphs cover the same pixel.
In 190 MHz RTL, the 24-letter draw went from 184 to 95 µs for one
shared column and from 165 to 111 µs for two. Runs with overlapping
ink took 186 and 168 µs, up 2 µs each.

On the 32-comment Dillo page in wremu at 60 MHz, median Page Down
went from 104.5 to 100.9 ms and Home from 99.5 to 95.6 ms. Wheel
down changed less, from 48.8 to 48.4 ms. All 15 viewport hashes
matched. These runs also include the clip shortcut for a fully
visible glyph run.

`pix-bench --windows` exercises X Composite's copy from a redirected
32-bit window to a 16-bit screen. Pixman can truncate the three channels
directly when the operation is SRC and the channel orders agree. Even
the general masked SRC path can skip loading and expanding the old
destination when all its channels will be overwritten. The test checks
RGB and BGR, both alpha formats, clipping, masks, alignment and reversed
rows. It also times six 400×400 copies after a warmup and checks every
pixel outside the timed loop.

For matching channel orders, Pixman can use `copy565.w` for eight
colors at a time. The converter peels up to seven pixels if that aligns
both addresses on 16-byte boundaries. It checks each row, so odd pitches
and negative strides can still use the line path. Use `pix-bench --windows`
to exercise every source and destination offset within a line.

For other alignments, Pixman selects `pack565` when Linux
advertises it. Each instruction converts two pixels. Scalar operations
handle the edges and the whole row on older cores. In the 190 MHz RTL
model the same 400×400 copy took 39.34 ms through the original general
path, 14.03 ms with the direct scalar conversion and 2.66 ms with
`pack565`. This measures presentation into a 16-bit surface. It
doesn't include the cost of rendering the 32-bit source.

At 190 MHz with the 2 MiB L2, Pixman drew the same RGB565 text mask
in 117–118 ns/pixel on a flat background, down from 277. It saves the
last pen, destination and exact blend for each mask value in a 2 KiB
per-thread table. The varied-background test went from 282 to 284
ns/pixel. Three samples decide whether to try the table. Each lookup
still checks the actual destination pixel.

For wide spans, Pixman checks `AT_HWCAP` and uses `fill.w` for aligned
lines, with scalar edges. The initial loop filled 16 words per pass.
Full 16-bit fills on the board took 1.49 ms
instead of 5.88 ms, 32-bit fills 2.96 ms instead of 16.69 ms. The
32-bit test is an offscreen surface. The desktop still uses RGB565.
Forcing the capability bit off also passed all the pixel checks.

The current loop fills up to 64 words per pass and joins adjacent
rows that occupy the whole stride. `pix-bench --fills` checks widths,
alignments and padding, times six fills after warmup and checks the
final image. At 190 MHz in Verilator the 1024×768 fill went from
1.52 to 1.22 ms at 16 bits and from 3.02 to 2.46 ms at 32 bits.

The pixel build adds `blend565` for opaque text and `addsat.b` for A8
masks. Pixman checks `AT_HWCAP` when it initializes its fast paths.
Older systems keep the cached blends. For disjoint, left-to-right
A8 glyphs with a solid source and matching coordinates, Pixman can
draw straight into the 565 destination. Combining marks, overlapping
boxes and runs clipped by the mask still use a temporary mask.

On the 190 MHz board the installed package took 46 ns/pixel over
both backgrounds. The same binary with hardware capabilities masked
off took 114 and 284 ns/pixel. A row of 24 separated 8×12 glyphs took
233 µs, down from 1,242 µs with the fallback. For overlapping glyphs
the times were 503 and 1,602 µs. Both paths passed the pixel reference,
405,504 A8 byte checks, narrow stems at widths 1 through 17, and
clipped, overlapping and translated glyph tests.

We switched only Xorg's Pixman library on the new bitstream and ran
the local Dillo discussion benchmark above. These times include the
browser, Xorg and the synchronization round trip. They exclude
physical input and display scanout.

| Comments | Page Down before → after (ms) | Wheel down before → after (ms) |
| ---: | ---: | ---: |
| 160 | 69.8–71.4 → 47.0–48.3 | 32.7–33.1 → 26.8–26.9 |
| 480 | 69.7 → 49.0 | 32.9 → 29.0 |

Each measurement is the median of three actions. Ranges cover two
runs. The first Page Down during loading took 111 ms on the 160-comment
page. The viewport hashes matched across all 12 page and scroll
positions compared. The last visible update on the 480-comment
page still took about ten seconds.

On the subsequent pixel build with descriptor reuse, we tested another
Dillo change. Dillo grows short vectors geometrically and keeps up to
two position references inside each size request. Once it has measured
the line height, it checks the float boundaries again. It can reuse the
break if those inputs stayed the same and hyphenation didn't insert
words. It can also classify very loose lines before doing a division.

| Comments | Last visible update before → after (s) | Browser CPU before → after (s) |
| ---: | ---: | ---: |
| 160 | 3.97 → 3.41–3.43 | 3.27 → 2.72–2.73 |
| 480 | 9.70–9.73 → 8.13–8.14 | 8.65–8.67 → 7.05–7.06 |

These runs used the same 190 MHz hardware and libraries. Ranges cover
two launches. First content appeared in 1.32–1.37 s. In separate runs
the first Page Down during loading took 107 ms on both pages. On the
48-paragraph `--layout` page, resizing and repainting took 212–236 ms
across the four widths, down from 242–266 ms. All 21 viewport hashes
matched. We also checked floats and soft hyphens with a test build
that recalculated the proposed shortcuts. It confirmed the same line
metrics, breaks and heights for over 21,000 decisions.

The FLTK Xft backend also remembers advances for printable ASCII in
each font descriptor. Measuring a word then takes a sum of short
integers. Mixed text, rotated fonts and requests for ink bounds still
use the full Xft path. `width-bench` checks 23,328 strings against
`XftTextExtents32` across 12 font selections and three sizes. The
checks include explicit lengths, UTF-8, embedded NULs and widths that
wrap Xft's signed 16-bit result. On the same pixel build, timing
100,000 words of 1–16 characters gave 14.99 µs per word before and
2.80 µs after. With the same Dillo binary the 480-comment load went
from 8.07 to 7.71 s. All 84 layout and resize hashes matched.

For resident glyphs with one-byte indices, Xft can fill a Render request
in the same pass that checks the font cache. `startx /xft-bench` compares
explicit glyph draws with draws of 8-, 16- and 32-bit strings. It checks
an ordinary line, mixed scripts and a missing character before
timing 240 draws. On the 190 MHz RTL model the 50-glyph line took
23.65 µs of client CPU time per draw, down from 78.10 µs. Both pixel
hashes were `a20198d5`. This timing excludes Xorg CPU time.

Xterm supplies an explicit position per glyph through
`XftDrawCharSpec`. When each position matches the previous glyph's
advance, Xft can pack the whole row as one Render element. A shift on
either axis takes the general path. `xft-bench` checks both shifts
independently against two separate string draws. In the 190 MHz RTL
model the positioned 50-glyph line took 75.45 µs of client CPU time
before the change and 25.01 µs afterward. The ordinary string took
22.75 and 22.82 µs. Both libraries matched the reference draws and
returned the hash `a20198d5`. In the 60 MHz emulator the positioned
test went from 330 to 117 µs. A separate test checked runs of 1 to
4,097 characters, including the ends of the local packing buffers.

In a separate 3 GiB wremu run with Dillo, the median browser CPU
time over 70 Page Downs on the 32-comment page fell from 29.23 to
20.37 ms. Xorg took 86.36 and 86.85 ms. Median time to paint fell
from 141.00 to 130.89 ms. The 522 viewport samples across five pages
matched between libraries. These emulator times aren't board timings.

For one-byte Render glyph IDs, Xorg checks the first hash slot
directly if the ID fits the table. An absent, deleted or colliding
entry still goes through FindGlyph. From an X terminal, run
`/tmp/render-glyphs "$(pidof Xorg)"` after copying the test there.
Omit the PID to time the whole request instead of Xorg CPU time.
The test encodes each glyph as eight pixels and checks them after
collisions, deletion, replacement, switching sets and resizing the
table. It also exercises 16- and 32-bit IDs.

On the 190 MHz RTL model a string of 96 one-row glyphs cost Xorg
276.65 µs, down from 335.88 µs. These are medians of seven batches
of 64 requests. In the 3 GiB wremu browser test with the faster Xft
library, median Page Down took 127.53 ms with the Xorg change and
130.89 ms without it. The same 261 viewport samples matched.

Dillo now scans for line breaks by testing the leading byte of each
dividing character before comparing the rest. The table contains
hyphen-minus, soft hyphen, hyphen and em dash. A UTF-8 continuation
byte can't start any of them. With the FLTK cache in both runs, this
reduced the 480-comment load from 7.71–7.79 to 7.32–7.37 s. The fresh
Buildroot binary took 3.16 and 7.30 s on the 160- and 480-comment
pages, with first content in 1.31 and 1.32 s.

The text layout vector keeps inserted words in a second array. Patch
0012 tracks the length of the contiguous prefix even when all words
are in the main array. A single unsigned comparison handles most
lookups. In a host test with ASan and UBSan, 640,000 mixed changes
and 40,071,557 reads matched `std::vector`, including shrinking through
the inserted words.

On the KV260 with cross-fetch pairing at `82737fe0`, alternating the
previous and updated browser in one session gave 3.10–3.11 s and
3.00–3.05 s for the 160-comment page. At 480 comments the last
visible update went from 7.19 to 6.94 s. The updated binary showed
the first content in 1.27–1.28 s and responded to Page Down during
load in 103–107 ms. All 92 viewport hashes matched across scrolling
and the four resize fixtures.

In a fresh Xorg session even the small image descriptors around the
source and destination Pictures could trigger a 4 KiB map and unmap
per glyph run. On C33, Pixman keeps up to four finalized descriptors
per thread. It still releases the pixels and runs the client's destroy
callback at the last unref. The descriptors live on the heap so a live
image can outlast its creator. `pix-bench` checks 576 such allocations,
including a final unref on a different thread.

With PC sampling enabled, two fresh sessions with the previous library
spent 50.7 and 51.2 ms of Xorg CPU time per Page Down on the 32-comment
fixture. The two intervening sessions with reuse enabled took 37.1 and
36.9 ms. These are medians of 70 events per session. Mapping and
unmapping 4 KiB pages accounted for 256 and 259 samples in the two
original sessions after loading. Neither updated run hit those calls.
Already warm sessions can see a much smaller difference.

For word-aligned A8 masks up to 11 pixels wide, Pixman now chooses the
row loop once per glyph. Both the mask and the 565 destination advance
by whole 32-bit words even with negative strides. The loop reads just
the covered pixels. `pix-bench` checks both color orders, all four
combinations of row directions and every width from 1 through 17.

On the board with the core at `82737fe0`, a run of 24 separated 8×12
glyphs took 132–134 µs, down from 229 µs. The overlapping case took
480–485 µs versus 483 µs. Four fresh Xorg sessions ran the 32-comment
page with the old, new, new and old libraries, in that order. Median
Page Down times over 70 events per session were 46.48, 44.48, 44.51
and 46.56 ms. Wheel down took 25.80, 25.19, 25.40 and 25.87 ms.
Page Down, wheel and Home returned identical strip hashes in all four
`--scroll` runs.

With the three-cycle blend and the 64-entry micro-TLBs, reusing clip
calculations across glyphs and batching the packed mask operations
reduced a flat RGB565 blend from 39 to 29 ns/pixel. A 24-glyph run
at an 8-pixel pitch took 91 µs, down from 127 µs. Overlapping glyphs
at a 6-pixel pitch took 383 µs, down from 470–479 µs. The pixel check
also covers 26 combinations of clipping and mask offsets.

We measured the desktop separately on the three-cycle core before
enlarging the micro-TLBs. Four fresh Xorg sessions with the old, new,
new and old Pixman builds took 43.26, 40.46, 40.05 and 43.11 ms per
Page Down on the same 32-comment page (medians of 70). The sampled
strips matched for every Page Down, wheel and Home event.

`kv260/tools/desktop-bench.py --core-time --only clip` runs
`shape-bench` on an otherwise empty display. It moves a 330×160 window
seven pixels over a rectangle, over a two-lobed X Shape window and
under that shape. It requests each layout with and without backing
store. Each sample covers both directions with an `XSync` after each
move. The reported median of nine pairs excludes two warmup pairs and
all readbacks. Pass the Xorg PID to measure server CPU time, as the
driver does, or omit it for elapsed time.

The test checks every pixel of a 504×240 area before and after moving
and again at the offset position. It also checks a stack of ten
siblings and a fill clipped to the shape with a nonzero clip origin.

In a 190 MHz RTL run with 256 MiB and the direct framebuffer, Xorg
patch 0013 reused sorted clip lists during top-level moves and skipped
irrelevant bands in rectangle fills. With Pixman through patch 0012,
moving over the shape went from 3.305 to 2.462 ms of Xorg CPU time
per move, and from 2.660 to 1.896 ms with backing store requested.
Moving underneath it went from 2.716 to 2.310 ms and from 1.549 to
1.335 ms respectively. Both servers passed all 21 pixel comparisons
of the full test area. These times exclude the window manager, input
delivery and display latency.

In a second boot with the updated Xorg, Pixman patch 0013 clipped
banded regions against a single rectangle and subtracted single
intervals directly. The two Xorg sessions used the following CPU
times, in ms per move. Each session checked 2,540,160 pixels.

| Stack | Backing store requested | Original Pixman | Updated Pixman |
| --- | --- | ---: | ---: |
| Over a rectangle | Off | 0.787 | 0.777 |
| Over the shape | Off | 2.469 | 2.298 |
| Under the shape | Off | 2.297 | 2.097 |
| Over a rectangle | On | 0.391 | 0.382 |
| Over the shape | On | 1.893 | 1.629 |
| Under the shape | On | 1.334 | 1.138 |

The same build produces `move-bench`. Run it with `DISPLAY=:0` on the
desktop or as the only client with `startx /move-bench`. It moves a
patterned child inside a fixed, unmanaged window. This isolates Xorg's
`CopyWindow` path from the window manager, mouse and other applications.
It checks pixels after moving out and back at widths of 768 and 767,
including odd pixel offsets. Each time includes an `XSync` round trip.
The display controller scans out independently.

On the 190 MHz board, the table gives median microseconds per move
for a 768×480 child at depth 16 over 11 samples per direction after
warmup.

| Pixels moved (x, y) | Original Xorg | Xorg with patch 0010 |
| --- | ---: | ---: |
| (+8, 0) | 12628 | 4922 |
| (−8, 0) | 13539 | 4920 |
| (+7, 0) | 17476 | 5661 |
| (−7, 0) | 17188 | 5087 |
| (0, +5) | 3037 | 3053 |
| (+7, +5) | 3719 | 3646 |

The horizontal moves overlap within each row. Xorg now calls `memmove`
for byte-aligned opaque copies with equal strides on ordinary memory.
With a vertical offset the rows are disjoint and already use `memcpy`.

Moving the window also exposes parts of the windows behind it. The
buffered analog xclock and the shaped xeyes with Present reuse the
pixmaps they already draw into. The clock's timer and the eyes' motion
handler keep them up to date even while covered. On the board, covering
and uncovering part or all of either window restored the same pixels.
The pupils and the hands of a clock with `-update 1` also changed while
hidden. Resizing invalidates the contents of either pixmap.

The XRender version of xeyes also keeps its pupil vertices between
resizes. For the usual symmetric polygon it can submit trapezoids
directly and keep subpixel motion. The general polygon path handles
asymmetries after fixed-point rounding. In wremu, 32 pointer positions
at each of five sizes, including a return to 150×100, gave identical
RGB565 hashes before and after the change. With Present, xeyes used
623 ms of process CPU time over the 160 moves, down from 1,212 ms.
The same pixel checks passed with Present and shaping disabled and
with `-distance`. Xorg CPU time changed little. The test didn't show
a consistent reduction in end-to-end drag latency.

Pixman reuses the smaller Y step when setting up A4 and A8 edges
and counts A8 samples with a multiply and shift. `pix-bench --edges`
checks both step sizes against wide integer divisions and checks
coverage on both sides of every horizontal sample threshold. In a
separate wremu comparison with the same xeyes binary, Xorg CPU time
for the 160 moves fell from 2.114 to 2.042 s with Present, from
1.645 to 1.568 s without Present and shaping, and from 2.206 to
2.127 s with `-distance`. All 480 screen hashes matched.

To include Fluxbox and the applications under the moving window,
run `drag-bench` over SSH on a running desktop. Leave the mouse alone
during the test. By default it creates a 768×480 test client. With
`--dillo` it moves the focused browser. Use the default, unmaximized
geometry. Other layouts can put the target within Fluxbox's three-pixel
snap distance of a nearby window or screen edge.

```sh
DISPLAY=:0 ./drag-bench 60
DISPLAY=:0 ./drag-bench 125
DISPLAY=:0 ./drag-bench 60 --dillo
DISPLAY=:0 ./drag-bench 125 --dillo
```

XTEST presses the title bar and sends 100 horizontal steps of seven
pixels, reversing every 20 steps. The program checks where the frame
ends up and reports when it received position changes, including the
longest gap and the last update relative to sending button release.
Observations are quantized by the test loop and include the final
`XSync`. A position event doesn't imply a distinct image reached the
monitor. XTEST bypasses USB, virtio and mouse acceleration.

Add `--trace` to collect position changes between input deadlines.
This mode waits on Xorg's connection while sending the same motion
sequence. It flushes the release immediately and prints the arrival
time and position of each change after the drag. It also reports the
worst input lateness. The first gap starts at the beginning of the
test. Use successive position changes for inter-update statistics.
The default mode keeps the original sampling schedule for comparison
with earlier tests.

With `desktop-bench.py --virtio-mouse`, XTEST positions the pointer on
the title bar. The host then sends a left press, a three-count motion
to start the grab, 100 seven-count motions and a release through the
simulator's virtio mouse. The same reports go to libinput and a second,
read-only evdev client in `drag-bench`. The test checks all 101 motions,
the net displacement and the final frame position. It uses the kernel's
monotonic release timestamp to include guest input and Xorg delays.
The initial grab can move the frame. The test tracks its position
during the 100 ms pause and starts counting updates and gaps at the
end of that pause, as in the XTEST run.
This starts downstream of the ARM's USB handling and motion coalescing.
It doesn't time the display controller or panel.

In the 190 MHz RTL model, `--only drag --only browser-drag --virtio-mouse`
with 256 MiB of scattered RAM and write-through scanout gave the following
results. The browser loaded the local 32-comment discussion. Its viewport
matched after the return trip. The whole run including boot and shutdown
took 3,280,553,126 clocks.

| Frame | Input | Position changes | Longest gap | Last change after release |
| --- | ---: | ---: | ---: | ---: |
| Test window, 768×508 | 125 Hz | 100 | 17.43 ms | 6.54 ms |
| Dillo, 940×648 | 60 Hz | 100 | 20.00 ms | 3.02 ms |
| Dillo, return | 125 Hz | 100 | 15.63 ms | 7.89 ms |

Libinput converts counts to pixels according to speed. A run at 60 Hz
turned 143 counts into 142 pixels, while 125 Hz turned 143 counts into
205 pixels. Use the measured pointer displacement for each run. Compare
XTEST runs separately because they send absolute pixel coordinates and
their input can queue behind rendering requests in the X server.

On the MMU build, Fluxbox requests `WhenMapped` backing store for its
frames. Xorg's Composite extension keeps the pixels for each frame
and its children together and restores exposed regions in the server.
This costs about 1.2 MiB for a 940×648 frame at 16 bits per pixel.
The server handles composition itself. KV260 uses a 15 ms client slice
so that the modesetting driver can publish changes between moves.
The one-bit WikiReader still runs without Composite at a 100 ms slice.

Composite also exposes a 32-bit ARGB visual. The root window stays
at 16 bits, so Fluxbox's `fbsetroot` uses `DefaultDepth` for the background
pixmap. Guessing 24 bits from the ARGB visual caused `XCopyArea` to fail
with `BadMatch`, leaving Xorg's grey weave in place of the blue gradient.

On the 190 MHz KV260, we moved Dillo with Hacker News loaded, starting
at its default 940×620 client size. The 60 Hz pass went partly off the
right edge, and the 125 Hz pass brought the window back. A trace of
successful `drmModeDirtyFB` calls with more than 300,000 damaged pixels
measured progress during each drag. The gap is the time between calls
finishing. Ranges cover two original and three updated runs per rate.

| Drag input | Large updates, original | Large updates, updated | Longest gap, original | Longest gap, updated |
| --- | ---: | ---: | ---: | ---: |
| 60 Hz | 17–18 | 80–81 | 193–212 ms | 41–45 ms |
| 125 Hz | 13–15 | 33–44 | 182–217 ms | 44–45 ms |

The 125 Hz runs finished 30–165 ms after release, down from 880–1,146 ms,
as observed by the test client. In two separate round trips we also
compared all 582,800 browser pixels before and after moving. Both matched.

After rebooting without tracing, we also dragged the same browser via
a virtual mouse on the ARM. Button and motion events went through
evdev, virtio and libinput. Each run sent 17 alternating 100 ms strokes
of 96 horizontal counts, adding 18 vertical counts per stroke for
diagonals. We ran each path once at 125 Hz, once at 500 Hz and twice
at 1,000 Hz. The longest interval between observed frame positions
was 39 ms. The last update arrived 7.8–29.4 ms after the guest received
the replay's release signal over UDP. This excludes the physical USB device
and monitor. The XTEST path showed more variation, with 24–172 ms
from release to the last update in four more 125 Hz runs.

Run `tools/x11-test.py --drm-bench` to time the guest's simpledrm
updates on a console image with X stopped. The ELF build of
`linux/x11/build.sh` includes `drm-bench`. It sets a 1024×768 RGB565
mode, paints a pattern, then reports the best of three timed batches
of `drmModeDirtyFB` calls after one warmup batch. Drawing and screenshot
readback are outside the timed interval. The host checks all 786,432
pixels while the guest still owns the display. The second rectangle
overlaps the first but leaves its first column exposed.

In the 190 MHz Verilator model with a 128 KiB L1 and write-through
scanout, changing only the framebuffer description in the device tree
gave the following guest times. The `memory-region` path lets simpledrm
use the kernel's RAM copy routine.

| Damage per call | Calls per batch | `reg` | `memory-region` |
| --- | ---: | ---: | ---: |
| 1024×768 at (0,0) | 1 | 42.722 ms | 7.621 ms |
| 256×96 at (64,80) | 4 | 5.519 ms | 1.004 ms |
| 256×96 at (65,80) | 4 | 5.557 ms | 1.171 ms |

On this image, init restarts `wr-console` continuously: it opens the
WikiReader's panel, which the KV260 lacks, and exits.

#### OpenGL on the C33

Mesa 7's Xlib driver runs inside the C33 application. It transforms
vertices, rasterizes triangles and writes an X image on the C33. Xorg
presents that image. The ARM display driver scans out the desktop.
The MMU build supports 1024×1024 viewports and 1024-pixel 2D textures,
enough for the full KV260 screen. The smaller panel build retains
its 256-pixel limits.

The compiler emits the floating-point instructions of the extended core
throughout the library. From a desktop terminal, run the fixed poses and
timed frames.

```sh
glxgears -geometry 400x400 -benchmark -frames 72
```

In `wremu-kv260` with four CPUs at 60 MHz and `--core-time`,
`desktop-bench.py --only gears` gives 16.8 FPS with the image of
`quad-160-fpu64` and 11.5 FPS with the one of `quad-160`. Both libraries
use the single-precision instructions, and only the first has the
double-precision and compare instructions. All eight hashes are the same.

Check the visual, all four color hashes and all four depth hashes
before comparing times. The test rejects a clamped viewport. On the
earlier panel-sized build a 400×400 X window silently got a 256×256
viewport. Those scores aren't comparable to a full 400×400 render.
The benchmark waits for X and GL to complete. Its time doesn't
include physical display refresh.

#### Shared images

The MMU build enables MIT-SHM for local X11 clients. Mesa allocates a
private System V segment with mode `0600`. The C33 application writes
the back buffer and C33 Xorg maps it read-only. The client marks it for
removal once both processes have attached. Xorg still clips and presents
the image, but the pixel data skips the X socket. ARM doesn't map this
segment as a graphics client. Mesa waits for the server to read the
pixels before reusing the buffer on both full and partial swaps. A server
without MIT-SHM or a failed attach leaves the ordinary XImage path in use.

Copy `shm-bench` and `glx-shm` from the MMU X11 test directory into
`/tmp`. With the desktop stopped, run

```sh
startx /tmp/shm-bench
startx /tmp/glx-shm
startx /tmp/glx-shm -- -extension MIT-SHM
```

`shm-bench` checks full and partial uploads including padding and the
surrounding pixels. On the 190 MHz RTL model, uploading a 401×300 image
to a pixmap and waiting for X took 3.96 ms with XPutImage and 0.76 ms
with XShmPutImage at depth 16. Depth 32 took 3.61 and 1.03 ms. These
are the fastest of three uploads after warmup. They exclude readback,
rendering and scanout. `glx-shm` overwrites the back buffer immediately
after copying a rectangle and checks every pixel in the X window.

It also draws two intersecting planes with opposite depth slopes
and repeats one at the same depth in a third color. `GLX DEPTH PASS`
checks the winning color and the 16-bit depth at all 8,192 pixels.
For flat RGB888 triangles, Mesa moves a shift out of the inner loop
and steps an unsigned depth accumulator. In a 190 MHz RTL comparison
with 24 timed frames, Gears went from 36.842 to 37.665 FPS. The color
and depth hashes agreed at all four poses.

The same client draws a 137×103 color ramp into the back buffer and
times three `glReadPixels` calls. It verifies every RGB and RGBA byte,
the padding between rows, and the bytes skipped at the start and end
of the unaligned output. The third call sets the green scale to zero
to exercise a real color transfer. Look for both `GLX READ PASS` and
`GLX COPY PASS`. The read times exclude drawing and verification.

For an RGBA8 buffer, Mesa can return normalized RGB or RGBA bytes
without converting through float just to clamp them. On the 190 MHz
RTL model the RGB read went from 22.67 to 2.30 ms, and RGBA went
from 23.72 to 1.08 ms. The green scale test still used the general
path (25.29 and 24.81 ms). All four Gears poses matched in color
and depth. Readback happens outside its timed animation loop, which
ran at 36.865 and 36.924 FPS respectively over 12 frames.

#### Direct scanout

On the MMU KV260, `startx` requests `C33Scanout` from the modesetting
driver. With the software renderer, simpledrm and the native RGB565
mode, Xorg can use the reserved display memory as its front buffer.
Kernel patch 0054 gives the privileged DRM master one GEM object
covering the visible pages. It can't be exported, mapped privately or
reissued while a mapping still exists. Ordinary dumb buffers keep their
own storage. A busy surface or an older driver or kernel automatically
uses the ordinary path. The single live surface can tear during refresh.
Composite still keeps the window contents in C33 RAM.

Run `tools/x11-test.py --direct` to require the Xorg log entry
`C33 direct scanout 1024x768, pitch 2048` during the desktop test.
With `--drm-bench`, compare `--present` and `--direct` on a console image.
Both time a row-by-row pixmap copy and the dirty ioctl, reporting the
best of three after warmup. The direct test also checks ownership,
geometry, mapping lifetime and pixels changed without a dirty ioctl.
Both paths matched all 786,432 pixels in wremu with 3 GiB and in
Verilator with 256 MiB and `--write-through`.

On the 190 MHz board with 3 GiB and `c33-linuxd -o`, two runs per path
on the same boot gave these times.

| Pixmap area | Ordinary buffer | Direct scanout |
| --- | ---: | ---: |
| 1024×768 at (0,0) | 14.69–14.86 ms | 7.77 ms |
| 940×620 at (40,64) | 11.54–11.63 ms | 5.68–5.71 ms |
| 940×620 at (41,64) | 12.33–12.44 ms | 6.12–6.17 ms |

With Dillo displaying Hacker News, three round trips per setting used
the same Xorg module and changed only `C33Scanout`. During the 125 Hz
return drag the client observed the final position 47–129 ms after
release with the ordinary buffer and 13–15 ms with direct scanout.
The corresponding traces contained 34–41 and 53–55 large damage calls.
The latter measure Xorg progress even though the pixels are already
visible to the display controller when Xorg calls `drmModeDirtyFB`.
All six round trips preserved all 582,800 client pixels. These tests
don't measure the monitor's refresh or physical input latency.

On the same board, changing to the 2 MiB L2 and read ahead gave
3.41–3.42 ms for the full-screen direct copy and 2.69 ms and 3.12–3.14 ms
for the two browser-sized copies. These are two boots with the same C33
kernel, X server and display mode as above. A 1.5 MiB DMA read through
the ARM window took 3.87–3.94 ms with 64 KiB requests. The display
controller still reads scanout memory independently.

Three more Dillo round trips gave 71–72 large damage calls during each
125 Hz return drag and a last position update 8.5–10.6 ms after release.
The longest gap between position updates during those passes was 24.1 ms.
All 582,800 client pixels matched on each return. The supplied drag test
allows five pixels of frame offset for the title-bar grab and border.

#### Edge snapping

Fluxbox normally snaps the frame to nearby edges within 10 pixels.
With seven-pixel mouse steps the frame could stay put for three
successive inputs. The KV260 default now keeps a three-pixel snap
distance. This also narrows the edge used for workspace warping.

We ran `drag-bench 60 --dillo --trace` and the corresponding 125 Hz
test with Dillo showing Hacker News on the
190 MHz build at `64401297`. Four fresh desktop sessions used 10, 3,
3 and 10 pixels in order. Each session ran three round trips. These
are medians across the six runs per setting and direction.

| Motion | Snap | Position changes | Longest gap between changes | Last change after release |
| --- | ---: | ---: | ---: | ---: |
| 60 Hz | 10 px | 85 | 49.91 ms | 2.67 ms |
| 60 Hz | 3 px | 100 | 17.50 ms | 2.71 ms |
| 125 Hz | 10 px | 85 | 23.33 ms | 3.75 ms |
| 125 Hz | 3 px | 97 | 17.06 ms | 7.42 ms |

The smaller threshold made movement more continuous. The last event
at 125 Hz took longer to arrive. Every round trip restored all
582,800 client pixels, and the exposed gradient matched the root
pixmap. The timings describe X11 events, excluding physical scanout.

### glibc

`linux/toolchain-gnu.sh` builds the same ABI's toolchain with glibc 2.44
as `c33mmu-linux-gnu-`, in `~/wr-linux/toolchain-gnu`: binutils, GCC's
first pass without C library headers, the kernel's UAPI headers and
glibc, then the final GCC with C++ and the shared runtimes. The port is
`linux/glibc/`: `sysdeps/c33` and `sysdeps/unix/sysv/linux/c33` as an
overlay on the release branch, and patches for the C33 relocations in `elf.h`
and `c33_set_tls` in the system call list. It is soft-float, with `long
double` as `double` and 64-bit `time_t` and `off_t`. The dynamic linker
is `/lib/ld-linux-c33mmu.so.1`, which binds every PLT slot at load.

```sh
# In the build VM: the toolchain, then the test programs of
# linux/glibc/tests/ and the stripped runtime in linux/artifacts/kv260-glibc.
./linux/toolchain-gnu.sh
./linux/glibc/tests.sh

# On the host.
kv260/tools/glibc-test.py
```

`tools/glibc-test.py` writes the runtime into a copy of the ELF image,
`ld-linux-c33mmu.so.1` to `/lib` and libc, libm, libgcc_s and libstdc++
to the multiarch directory `/lib/c33mmu-linux-gnu`, beside musl's, and
runs each program dynamically linked and `-static`: start-up, soft-float
`printf`, `setjmp`, threads with TLS, cancellation in a blocking `read`,
signals with `ucontext`, `fork`, `vfork`, `posix_spawn`, `makecontext`
and `swapcontext`, `dlopen`, and C++ exceptions, `std::thread` and
`thread_local` destructors.

`tools/guest-run.py` runs any commands on a copy of the ELF image, for
test programs that qemu-c33 cannot run (robust futex lists, `mq_notify`,
pidfds): `--install HOST:GUEST` writes files or a directory tree into the
copy, `--grow MIB` enlarges its file system first, and each command's
exit status is printed. glibc's own tests run there at their build-tree
paths, with the build tree's `ld.so` and `--library-path`, and musl's
libc-test programs with the toolchain's `libc.so` as the loader:

```sh
kv260/tools/guest-run.py --grow 128 --install DIR:/ "sh /run-tests.sh"
```

### Large C33 programs

nextpnr, the place-and-route program of the open Primer 20K build, runs
as a C33 Linux program with doubles in hardware. The routed design is
byte-identical to that of a native build. The
[Primer README](../rtl/boards/tang_primer_20k/README.md#nextpnr-on-the-c33)
has the build script, instruction counts and profile.

### On the RTL core

`make -C kv260 rtl-cpu` builds `kv260/build/wremu-kv260-rtl`: `kv260.c`
with the Verilated extended core and translation unit (`rtl/c33_core.sv`,
`rtl/c33_mmu.sv`) in place of the emulator's CPU, so every instruction of
the run executes on the RTL. Each memory request completes in the cycle it is
made. The RTL runs about forty times slower than the emulator's core, so
`-c` makes the timers count core clocks instead of wall time, and an idle
core skips to the next timer deadline.

This harness instantiates one RTL core. For [multicore RTL tests](SMP.md#build-and-run)
build `linux-test` with `LINUX_CORES=2` or `LINUX_CORES=4`. The functional
`wremu-kv260` emulator selects the count at runtime with `-p`.

```sh
make -C kv260 rtl-cpu
kv260/tools/mmu-test.py --disk root.img \
	--emulator kv260/build/wremu-kv260-rtl --core-time --timeout 3600
```

The whole test, mmutest and the compiler tests, takes about 17 minutes.
The ELF system runs on the RTL core the same way:

```sh
A=linux/artifacts/kv260-mmu
kv260/tools/mmu-test.py --disk $A/linux.img --mmutest $A/mmutest-elf \
	--musl-tests $A/musl-tests --no-compilers \
	--emulator kv260/build/wremu-kv260-rtl --core-time --timeout 3600
kv260/tools/x11-test.py --emulator kv260/build/wremu-kv260-rtl --core-time \
	--timeout 21600
```

mmutest and the musl regression programs take about 7.5 minutes, and the X
test about 11.
`RTL_TRACE=N` lists each instruction retired from cycle N on, with the
registers, on stderr. `make -C rtl test-mmu` runs `rtl/mmu_test.S` on the
RTL in lockstep with the emulator's core.

## The fabric

`rtl/kv260_c33_linux.sv` is the machine in the fabric: the extended core
and the translation unit, the S1C33E07 blocks of `rtl/kv260_linux_io.sv`,
the internal RAM in block RAM, a boot ROM (`rtl/linux_boot.S`), and the
guest RAM in the PS DDR through the Primer's first-level cache and
the KV260 second-level cache. Accesses to
`0x00400000-0x004fffff` wait in a one-entry slot for the ARM, which serves
the virtio devices and the power register with the code of `virtio/`. The
ARM reaches guest RAM through a window port whose accesses pass through
both caches, so the virtio copies read and write the data the core uses.
The guest's serial registers and the ARM's console ports share byte
queues. The baud registers still read back, but the link runs at the
consumers' pace. Each new receive byte raises the guest interrupt.
TX-ready and input-full stop either writer when its queue fills.
`make -C kv260 test-console` checks the queues, interrupt events,
clock gating and backpressure across pointer wraps.

The default single-core Linux design has separate 128 KiB instruction
and data caches.
The data cache is direct-mapped. The instruction cache has 2,048 sets
of four 16-byte lines. It reads a word from each way in parallel and
predicts which one to use with a two-bit entry indexed by the folded
physical line address. The full tag must match before the CPU can use
the word. A wrong prediction updates the entry and retries the fetch
without reading L2. A miss fills an empty way first, then uses a
three-bit tree per set to approximate least-recently-used replacement.
CPU and ARM stores check all four instruction tags and update matching
bytes in both caches. Smaller builds use a direct-mapped instruction
cache. The [SMP design](SMP.md#memory-and-ordering) gives each core
of the quad 128 KiB for instructions and 128 KiB for data. A store
updates matching bytes across all the cores.

The 2 MiB L2 has 8,192 sets of four lines each. Each L2 line holds four
16-byte words. On sequential reads
L1 looks one word ahead. A copy stream can continue into the next
128-byte pair within the same 4 KiB page. L2 recognizes
forward and backward streams and reads the next 256 bytes into one of
two alternating buffers in distributed RAM. It can issue this burst
behind a demand read. Both requests have the same AXI ID and stay in
one 4 KiB page. The WikiReader selects a 1 MiB L2 without these buffers.

On the Linux machine, a separate 16-entry buffer in distributed RAM
lets L1 read ahead without another L2 command. On a read hit, L2 uses
the data port during the tag check to fetch the other 16-byte word of
the same 32-byte pair. It then uses spare UltraRAM reads for the
rest of the line and, if resident, the other line in the 128-byte
pair. New requests take priority. A full store to another pair
can overlap these reads. An accepted store invalidates its indexed
slot even if the old data arrives on the same edge. On a miss L2
saves each word it installs, skipping a speculative line if it
would replace a dirty or resident line.

L1 checks the full address against both pending stores and the
L2 buffer. It can take a word while stores to other addresses
drain. A simultaneous store to the requested word cancels the
result. An aligned copy or the tail of an unaligned one can use
the word and install it in L1 on the same clock. The duplicate
tag RAM can still look up a following store. Another load at
that point retries its lookup. The stream predictor sees
these reads too, so a forward or reverse scan still triggers the next
256-byte burst. The window tests read 4 KiB in each direction in
256 separate steps. They check every byte, require all 15 speculative
bursts and allow at most 64 reads on the L2 command port.

On the Linux machine L1 can replace a store in its mailbox on the
edge where L2 takes it. A run of full 16-byte stores to the same
64-byte line shares the first tag lookup. The first hit updates
the replacement and dirty bits, and the remaining words go straight
to that way. This frees the tag port to start a lookup of the next
line while the last word is written. On a miss or in the write-through
range, a separate register holds the outgoing AXI data until the bus
takes it. L2 checks the line and write policy again for every store.
A read, a partial store or a map update ends the run. AXI backpressure
and same-word interlocks still apply.

`make -C kv260 test-l2` checks that L2 accepts 16 stores across four
resident lines in 16 clocks, forwards and backwards, under both write
policies. It reads the last word back first. The AXI test varies the
address and data handshakes independently,
fills the write response queue and crosses two 256 KiB DMA frames
mapped in reverse order.

On a demand miss, a buffered pair can fill the cache while the other
buffer receives the next burst. A resident copy wins and the extra line
can't evict a dirty victim. Stores and writebacks invalidate matching
pairs even if the read is still in flight. A registered write port and
two-deep UltraRAM cascades keep the tag comparison off the RAM write
enables. A new command targeting the word being written waits a clock.

The ARM window at `0x400000000` spans 4 GiB. The driver maps only the
assigned RAM. In linear mode the L2 adds the offset to a single DMA
base. In block mode a table translates each 256 KiB guest block to
an aligned 36-bit DMA address in either PS DDR bank. The block number
includes the L2 tag and the upper set bit. The table lookup runs
alongside a cache probe, or while
reading a dirty victim for writeback. A cache hit still takes the same
number of clocks.

With the core stopped, write 0 at `0x5c`, append all 16,384 DMA frame
numbers (address bits 35 through 18) at `0x60`, check the count there,
then write 1 at `0x5c`. Its upper three bytes read as `MAP`. Bit zero
stays clear until the table is complete. The driver points unused
entries into its own allocation. The guest size in MiB at `0x50`
independently bounds core accesses.

Forwarded requests enter a one-entry queue before reaching the mailbox.
This keeps address decoding off the core's busy signal. While bit 5 of
the control register holds dispatch, a queued request from the core
can wait while the ARM accesses RAM through the window.

A load already in the mailbox holds the data port until the ARM answers.
Waiting for the window at that point would deadlock. Before a RAM copy
or disk completion the daemon sets the hold bit and checks the mailbox.
If it's occupied, the daemon releases the hold and answers the request
first. The daemon can also use the window while handling a forwarded
store, since that store has already released the data port.

The second-level cache writes back, so stores from the guest reach the PS
DDR late. Registers `0x54` and `0x58` give a range of guest RAM that the
cache writes through: each store goes to memory as one AXI beat with the
byte strobes, a cached copy of the line is updated without being marked
dirty, and a miss does not allocate a line. The first-level cache writes
every store through already. With the framebuffer in the range, the PS DDR
holds the current image for other readers, such as the display controller.

The ARM's loader writes the kernel and the device tree through the window
while the core is held in reset, then the tree's address and the entry
point, which the boot ROM loads into `%r7` and jumps to. The register
block is listed at the top of `rtl/kv260_c33_linux.sv`;
`host/c33linux.c` is the loader shared by the testbench and the daemon.
It sets the guest RAM size, framebuffer location and CPU frequency in
the tree. The software emulator shares the tree patcher and sets the
memory layout when given `-m`.

`make -C kv260 linux-test` builds `kv260/build/linux-test`, the fabric in
Verilator with the ARM side played over the AXI ports and the PS DDR
modelled behind the HP port. It takes wremu-kv260's command line,
including `-m MIB` for the guest RAM.

`linux-test` scatters blocks across both DDR banks above 2 GiB. Use
`-M` to exercise the same path at smaller sizes. `make -C kv260
test-window` also runs `--test-map`, which checks transfers through all
12,288 guest blocks at 3 GiB, evictions, the physical backing store
and the write-through scanout boundaries.

```sh
make -C kv260 linux-test
kv260/build/linux-test --test-window
kv260/tools/mmu-test.py --disk root.img --emulator kv260/build/linux-test \
	--ram 256 --timeout 10800
```

For longer runs, `make -C kv260 linux-test-pgo` builds a faster
`kv260/build/linux-test-pgo` alongside the regular simulator. Pass that
path to `--emulator`. It needs Clang and a matching `llvm-profdata`
(`xcrun llvm-profdata` on macOS). Override `PGO_CXX` and `LLVM_PROFDATA`
to select another installation. The build profiles the window test and
the first 9.5 million clocks of a diskless 256 MiB boot, then recompiles
with the merged profile. It uses `vmlinux` and `kv260.dtb` from
`linux/artifacts/kv260-mmu` by default. Set `LINUX_KERNEL` and
`LINUX_DTB` to train on another build.

On an 83,054,451-clock Linux run with fixed disk and entropy inputs,
`wc`, gzip decompression, checksums and the user copy test, the optimized
build took 69 host CPU seconds compared with 93 for the regular build.
The console log and both simulator profiles matched byte for byte.

For repeated benchmarks on disposable images, `tools/guest-run.py`,
`tools/mmu-test.py` and `tools/x11-test.py` accept `--fast-poweroff`.
After the tests they tell BusyBox to power off the guest directly with
`poweroff -f`. This skips init's shutdown hooks and delays. Leave the
option off when testing shutdown itself. The runners still check for
guest poweroff and AXI errors on the fabric.

At 190 MHz, a run of the mutex and process startup benchmarks, gzip
decompression, `wc` and six desktop program launches took 576.6 million
simulator clocks with normal shutdown and 192.0 million with
`--fast-poweroff`. Two one-second waits during shutdown accounted for
380 million clocks. The timings printed by the programs exclude shutdown.

`--test-window` first holds the core in reset and checks 1, 2, 4, 8 and
16-byte beats in FIXED, INCR and WRAP bursts. It checks reads and writes
separately against full-width transfers. Both ports exercise byte strobes,
unaligned starts, 256-beat bursts, stalls and incorrect WLAST signals.
The register tests also send write data before the address and read
back consecutive registers at several widths. The test drives 4,096 writes
to twelve lines that share an L2 set, checks the data against a byte
model across evictions, and checks the write-through line in DDR.
Both traversal directions must read a fresh page with 15 speculative
bursts after the initial demand block. The test checks late replies,
stores to prefetched data, dirty evictions, stalled addresses and the
limit of two outstanding reads. `make -C kv260 test-l2` checks the AXI
write queue, back-to-back masked writes, neighbor reads in both
lines of a pair and cancellation by a later store. The window test
also requests just the upper 64 bytes of each pair, including after
a store. These reads must return exactly four words from the right
half of the buffer. `make -C rtl primer-ddr3-test` exercises the
L1 with randomized hit and stall patterns, checking that requests
stay stable until accepted by L2.
The testbench drives the machine's AXI ports directly.

Finally, both `--test-window` and `--test-map` release the core into
a small PE program. It posts two stores to adjacent device registers
and echoes word, byte and halfword loads. The simulated ARM delays
each response and holds off the next request while writing and reading
guest RAM through the window. The test checks request order, widths,
offsets, payloads and the final marker.
The ARM interconnect is part of the Vivado block design.

`make -C kv260 test-ram` runs a short C33 program from DDR. It writes
distinct patterns to all 5,632 words of A0 and DSTRAM, checks consecutive
stores, byte and halfword updates, and runs code from both banks. The
program powers down the guest on success. It uses the C33 binutils in
`CROSS_COMPILE` and the loader's usual device tree, which defaults to
`linux/artifacts/kv260-mmu/kv260.dtb` and can be set with `LINUX_DTB`.

The internal data port uses the registered address, size and store data
from the I/O path. Each accepted write goes to block RAM when its reply
is consumed. Consecutive stores can issue every clock. A load immediately
after a store to internal RAM waits one clock for the port, and a fetch
that collides with the store retries. The normal read latency is unchanged.

`LINUX_TEST_PROGRESS=N` prints the clock count and the last retired PC
every N clocks. `-f N` copies 16 framebuffer rows through the window every
N clocks under the hold bit, the way `c33-linuxd -w` does; with `-F` as
well, the copies are made without the hold bit, and the window read times
out at the first forwarded load of the boot. `-w` sets the write-through
range to the framebuffer, the way `c33-linuxd -o` does. The framebuffer
in the DDR model is compared with the framebuffer read through the window
when the guest prints `FB-CHECK` on the console, which ends the run, or at
the end of the run, and the count of 16-byte words that differ is printed.

`LINUX_TEST_PROFILE=run.tsv` records cumulative counters at boot, at the
newline of each console line and at exit. Subtract rows to measure a guest
operation, including its console output and clocks spent serving virtio.
The twelve columns from `run` through `sleep` classify each clock once.
`retired` counts retirement events. Add `paired` to count both words of
each pair, including prefixes and instructions issued in the second
lane. `walks` counts page table walks started,
`walking` counts clocks with the walker active, and `d_refills` and
`i_refills` count copies from the shared TLB into the data and instruction
micro-TLBs.
The 32-bit L2 counters include the loader's transfers in the boot row.
`l2_misses` counts line fills. Stores that bypass the cache count only
in `l2_writes`.

`conditional` counts resolved conditional branches and `mispredicted`
counts wrong directions. `load_compare` counts compares that used a
returning load. Of those, `load_branch` paired with a conditional branch
and `load_recover` corrected the predicted path. `return_overlap`
counts returns that finished on the stack response and `return_recover`
counts wrong return addresses among them.

`LINUX_TEST_PC=pcs.tsv` counts retired instruction words by virtual PC
between the same console lines. Each row gives the ending clock, the PC
in hex and the count for that interval. A paired EXT contributes one word
at its own address and one at the following PC. The counts for an interval
sum to the change in `retired` plus the change in `paired` in the profile
above. Use the guest's `/proc/PID/maps` and the matching unstripped ELF
files to identify hot functions.

By default the counts combine all processes at each virtual address.
Set `LINUX_TEST_PC_CONTEXT=1` alongside `LINUX_TEST_PC` to add a
fourth column. It contains the page table base and ASID from PTBR for
user instructions, or zero for supervisor instructions. Run the report
with `--pcs` to list the busiest address spaces. Add `--ptbr 0x...` to
select one before applying `--image`, or `--ptbr 0` for the kernel.
Shares still use all retired words in the interval as the denominator.
PTBR identifies an address space within the sample. The kernel can
reuse a page table and ASID, so keep intervals short around process
exits or an `exec`.

To compare cores, use the same Linux kernel, DTB, desktop disk and text
on both runs. The following commands use the defaults under
`linux/artifacts/kv260-mmu` and fix the input to a revision of this file.
The benchmark works on a temporary disk copy, boots with 256 MiB of
mapped RAM and times decompression, decompression with sorting and
`dillo --version`. The Dillo interval includes loading the executable
and libraries. Use `desktop-bench.py` for page rendering.

```sh
make -C kv260 linux-test
git show 6a0e8271:kv260/README.md > kv260/build/commands.txt
python3 kv260/tools/command-bench.py --text kv260/build/commands.txt \
    --profile kv260/build/commands.tsv
python3 kv260/tools/profile-report.py kv260/build/commands.tsv \
    --exact --start BEGIN --end END
```

The command mix runs between the `BEGIN` and `END` output lines.
`--exact` avoids matching a marker within an echoed command. The full
run starts at kernel entry and ends at power off. Each run checks the
byte count, line count, Dillo banner and command exit statuses. Add
`--report-only` to `command-bench.py` to summarize an existing TSV.

Use `tools/profile-report.py` to subtract counters and check that the PC
counts agree for each interval. The following example measures the first
guest-run command between its echo and its completion marker. Substitute
the load biases from the guest and the corresponding unstripped builds.
Omit `--image` to rank individual PCs or omit `--pcs` as well for a counter
report alone.

```sh
python3 kv260/tools/profile-report.py run.tsv --pcs pcs.tsv \
    --start 'guest-run-0=$?' --end 'guest-run-0=0=' \
    --image 0=vmlinux --image 0x2aaab000=libc.so \
    --image 0x55555000=busybox_unstripped
```

The first table reports clocks, including stalls. The symbol percentages
in the second table use retired words. A delay in a memory request can
cost many clocks while its load contributes just one word.

### Build and timing

`make -C kv260 fpga-linux` runs Vivado in the VM. The default output
directory is `/tmp/kv260-vivado/c33-linux` (`FPGA_LINUX_OUT`). It holds
`kv260-c33-linux.bit.bin`, the checkpoints and the clock, timing, routing
and utilization reports. `hierarchy.rpt` breaks utilization down by module.
The single-core defaults in Vivado and Verilator are a 175 MHz target
and `LINUX_CACHE_INDEX_BITS=13`, or 8,192 lines of 16 bytes each (128 KiB).
Use `LINUX_CLOCK_HZ=165000000` for the [combined single-core
build](PERFORMANCE.md). The simulator rounds the DDR model's 240 ns
read latency to the nearest clock. Changing either setting rebuilds the model.
An explicit `CLOCK_HZ` or `CACHE_INDEX_BITS` also applies to Linux unless
the corresponding Linux variable is set. The WikiReader fabric still
defaults to 140 MHz and 64 KiB.

The [SMP machine](SMP.md) uses private caches and a separate output
directory ending in `-smp2` or `-smp4`. `LINUX_CORES=2` selects a 120 MHz
target and `LINUX_CORES=4` selects 160 MHz. The single-core L1 setting
doesn't change the size of the private caches.

To use the clock and L1 capacity of the earlier 140 MHz board build,
add `LINUX_CLOCK_HZ=140000000 LINUX_CACHE_INDEX_BITS=12` to either build.
Keep a separate `FPGA_LINUX_OUT` for each bitstream.

The clock wizard takes the PS's buffered 100 MHz clock. The build checks
that `clk_pl_0` is the master of the fabric clock and keeps 100 ps of
input jitter on it. The post-route pass adds setup uncertainty for
physical optimization, then restores nominal timing before checking
setup and hold. The default is 0.5 ns for one core, 0.12 ns for two
and 0.20 ns for four. `POST_ROUTE_GUARD_NS=0` skips the pass.

| Routed Linux design, Vivado 2026.2 | Original | 140 MHz board | Offline scalar | Offline paired | 190 MHz board |
| --- | ---: | ---: | ---: | ---: | ---: |
| Requested fabric clock | 130 MHz | 140 MHz | 190 MHz | 190 MHz | 190 MHz |
| L1 capacity | 64 KiB | 64 KiB | 128 KiB | 128 KiB | 128 KiB |
| Worst setup slack | +0.002 ns | +0.504 ns | +0.096 ns | +0.070 ns | +0.010 ns |
| Worst hold slack | +0.010 ns | +0.010 ns | +0.011 ns | +0.022 ns | +0.017 ns |
| CLB LUTs | 13,047 | 9,365 | 9,290 | 9,651 | 9,933 |
| CLB registers | 12,403 | 6,647 | 5,354 | 5,454 | 5,508 |
| ARM interconnect LUTs | 4,619 | 1,344 | 274 | 274 | 268 |
| MMU LUTs | 904 | 651 | 868 | 920 | 901 |
| Block RAM tiles | 26 | 26 | 48 | 48 | 48 |
| UltraRAM blocks | 33 | 33 | 33 | 33 | 33 |
| DSP slices | 4 | 4 | 4 | 4 | 4 |

The 3 GiB version retains the 190 MHz clock and 128 KiB L1. With
`POST_ROUTE_GUARD_NS=0.5`, Vivado reported +0.219 ns setup and +0.006 ns
hold slack across 23,723 endpoints. It used 9,959 CLB LUTs, 5,532
registers, 52.5 block RAM tiles, 33 UltraRAM blocks and four DSPs.
The block map itself occupies eight RAMB36s. The design as a whole
adds 26 LUTs and 4.5 block RAM tiles to the last column above.

The 2 MiB L2 build kept the same clock, L1 and 3 GiB RAM map. It met
timing at all 28,685 endpoints with +0.147 ns setup and +0.004 ns
hold slack. All 30,899 routable nets were routed. The design uses
11,354 CLB LUTs (9.69%), 5,758 registers, 68.5 block RAM tiles, all
64 UltraRAMs and four DSPs. The L2 accounts for 2,642 LUTs, including
164 used as memory. We also simulated a 256 KiB L1. It changed the
full-screen copy from 3.51 to 3.52 ms and cut the four shell workloads
by 0.9–1.9%, so the board keeps the 128 KiB L1.

The Linux core also enables the [branch history table](../rtl/README.md).
It adds 510 LUTs and 97 registers to the 2 MiB L2 build. At 190 MHz the
result uses 11,864 LUTs (10.13%) and 5,855 registers, with the same RAM
and DSP counts. All 31,080 routable nets were routed. Setup slack was
+0.037 ns and hold slack was +0.004 ns across 33,975 endpoints.

On the 3 GiB board we booted the same console image on each bitstream
and ran this sequence five times. The table gives medians in ms.
The 13,054 lines in the input are the strings from the same BusyBox
binary, 107,496 bytes before compression. The outputs matched on every run.

| Command | Static | With history |
| --- | ---: | ---: |
| `gzip -dc test.gz \| cksum` | 68.547 | 65.755 |
| `wc -l lines` | 19.133 | 18.281 |
| `strings ref-busybox \| sort \| cksum` | 123.399 | 119.476 |
| `dd if=/dev/zero bs=4096 count=256 \| md5sum` | 104.314 | 103.530 |

Boot through fast poweroff for the 20 commands took 520,651,611 and
503,638,395 clocks respectively. In Verilator, booting with 256 MiB
and running one iteration reduced empty cycles after redirects from
7,194,639 to 2,461,071. Other stalls absorbed some of that gain.
Total clocks fell from 114,420,724 to 111,175,330.

The [packed pixel instructions](MMU.md#86-packed-pixels) add a pair of
RGB565 blends and four saturating byte additions to the C33. Xorg runs
both through normal C33 instructions. The pixels stay in C33 registers
and memory. This path doesn't involve a virtqueue, a new buffer shared
with the host, or an ARM request for each draw.

The routed 190 MHz build with the pixel unit uses 11,951 LUTs (10.20%),
6,151 registers, 68.5 block RAM tiles, 64 UltraRAMs and 28 DSPs. These
are totals for the entire design. The net increase over the history
build was 87 LUTs, 296 registers and 24 DSPs.

The first route missed setup by 0.004 ns. An extra optimization pass
on the checkpoint reached +0.028 ns. Simplifying the fetch queue's
write enables lets the standard build meet timing with +0.118 ns setup
and +0.008 ns hold across all 37,043 endpoints. All 31,598 routable
nets were routed. On a flush the queue can still shift the payload
because the same clock clears its valid bits. The saved retry address
can also change speculatively while a fetch request is outstanding.
The core only reads it when the saved address is valid.

With wide fetch the extended core can now pair an EXT in the last
halfword of a fetch with an eligible consumer at the start of the next
queued fetch. Its other halfword stays in the queue. The first prefix
remains the restart address. The core issues delay slots and faulting
fetches separately. Decode checks the original first word for extended
opcodes while choosing the pair. The pixel unit samples its operands
separately to keep the load and store controls off the DSP inputs.

The directed RTL test saw 68 pairs across fetch boundaries, or 56
with memory stalls. The 190 MHz route used 12,251 LUTs and 6,241
registers, with unchanged RAM and DSP counts. Vivado reported +0.169 ns
setup and 0.000 ns hold across 37,287 endpoints, with all 31,987
routable nets routed.

On the board the same five repetitions of the four commands above
took 510,613,173 clocks before and 483,123,956 after, including Linux
startup and poweroff. The command medians in ms give a less noisy
comparison than the two boot times.

| Command | Within a fetch | Also across fetches |
| --- | ---: | ---: |
| gzip and checksum | 65.694 | 64.461 |
| Line count | 18.275 | 18.013 |
| Extract strings, sort and checksum | 119.795 | 118.786 |
| MD5 of 1 MiB of zeros | 103.381 | 99.196 |

In Verilator, booting with 256 MiB, running one iteration and powering
off went from 109,671,366 to 106,794,810 clocks. Checksums and line
counts matched on the board and in simulation.

The single-clock KV260 cache can start the next data lookup while it
installs a demand fill. For example, `copy.w` can submit its destination
store on the same edge that returns its source. With `EXTRA_READ_PORT=1`
the default single-core Linux machine uses separate 128 KiB instruction
and data caches.
They reuse the RAMs that previously held two copies of a shared cache.
A data fill can replace a line without evicting code at the same index.
Loads can follow stores to other indices without interrupting fetch.
The dual-clock Primer builds keep the shared arrays and a one-line
victim buffer for displaced code.

Every store, including a write through the ARM window, checks both
tags and updates each matching line. The instruction tag RAM has a
second port for this check. The cache saves both results through any
stall, then registers the write address, byte enables and data together.
A conflicting lookup retries until the write reaches its RAM. A store
that follows a data fill to the same index checks the incoming tag
directly. These paths avoid relying on the result of a block RAM read
during a write to the same row. With 8,192 rows each 16-bit slice uses
four 8,192 × 4 block RAMs to keep a bank select off the read path and
allow individual byte writes.

`make -C rtl primer-ddr3-test` compares both arrangements against a
memory model. The split cache test also keeps different lines at the
same index, writes to cached code and checks a store that hits both
caches. Run with `PRIMER_CACHE_INDEX_BITS=13` for both direct-mapped
and four-way instruction caches. The four-way test also forces wrong
way predictions, partial writes to all ways and replacement with eight
competing lines in each set. `make -C kv260 test-l1-verilator` repeats
the selected Linux configuration with multiple random seeds.

The 190 MHz route used 12,249 LUTs, 6,236 registers, 72.5 block RAMs
(four extra), 64 UltraRAMs and 28 DSPs. It met setup by 0.136 ns and
hold by 0.014 ns across 37,412 endpoints with all 31,979 routable nets
routed. On the board an overlapping 1 MiB move fell from 2.30–2.31 ms
to 1.98–1.99 ms. See the [copy measurements](../linux/musl/bench/README.md#overlapping-l1-refills).

Adding the 16-entry read buffer used 610 more LUTs and 21 more
registers. The 190 MHz route used 12,859 LUTs, 6,257 registers,
72.5 block RAMs, 64 UltraRAMs and 28 DSPs. It met setup by 0.051 ns
and hold by 0.010 ns across 38,509 endpoints. All 32,651 routable
nets were routed. Full-screen RGB565 copies on the board took
[2.86–2.88 ms](../linux/musl/bench/README.md#reusing-neighboring-l2-words).

The next build reduces `blend565` from four execute cycles to three.
For a product `256h + l`, rounding after division by 255 gives
`h + floor((h + l + 127) / 255)`. Each correction is 0, 1 or 2.
Compute both corrections alongside the sum of the high bytes. The
datapath test checks all 65,026 possible integer inputs to the
rounding step and 65,536 vectors per packed instruction.

At 190 MHz this version used 12,910 LUTs and 6,111 registers with
the same RAM and DSP counts. Vivado reported 0.030 ns setup and
0.000 ns hold slack with all constraints met at 36,376 endpoints.
All 32,581 routable nets were routed. In one boot of each bitstream
with identical software, `pix-bench` went from 42 to 40 ns per
pixel on both backgrounds. All pixel hashes matched.

Doubling the load and store micro-TLBs to 64 entries each cost 157 LUTs
and 96 registers. On the KV260 the 480-comment page's last visible
update went from 6.82 to 6.73 seconds on warm launches. In a separate
copy benchmark, the wider TLBs changed the aligned 1 MiB copy time by
less than 1%.

The [unsigned divider](MMU.md#87-unsigned-division) adds another 224
LUTs and 111 registers. A leading-bit comparison selects the initial
shift, then each subtraction produces one quotient bit. The 190 MHz
route uses 13,291 LUTs, 6,318 registers, 72.5 block RAMs, 64 UltraRAMs
and 28 DSPs. Vivado reported 0.135 ns setup and 0.014 ns hold slack
at 37,201 endpoints. All 33,056 routable nets were routed.

The 190 MHz build with [paired compares](../rtl/README.md) and
[longer L2 reads](../linux/musl/bench/README.md#reading-through-older-stores)
used 13,751 LUTs, 6,335 registers, 72.5 block RAMs, 64 UltraRAMs
and 28 DSPs. The board run used the CPU at `d6e43b8b` with the
cache changes, before binary32. Vivado reported 0.110 ns setup
and 0.003 ns hold slack across 37,470 endpoints. All 33,583
routable nets were routed. On the KV260, three 1 MiB copy runs
gave a median of 1.189 ms with aligned buffers and 1.176 ms
with the source displaced by one byte.

The first [binary32 unit](MMU.md#88-single-precision-arithmetic) used
916 LUTs, 371 registers and two DSPs. The whole design with this
unit routed at 190 MHz using 14,678 LUTs (12.53%), 6,780 registers,
72.5 block RAMs, 64 UltraRAMs and 30 DSPs. Vivado 2026.2 reported
0.042 ns setup and 0.002 ns hold slack across 38,433 endpoints,
with all 34,692 routable nets routed. The tightest setup path
runs from the execute instruction class to an L1 address input.

To meet that clock, decode now prepares the branch recovery
addresses and folds the data translation hint's offset before
the address calculation. A paired compare uses the predicted
instruction page for the hint even on a redirect. The MMU still
checks the full address and can retry on a different page. The
Verilator build checks recovery addresses, data hints and external
request acceptance against their original expressions.

The next 190 MHz implementation pairs register moves with dependent
arithmetic, rotates the high bits of the data translation hint, queues
forwarded I/O and adds `pack565`. Its binary32 unit handles two quotient
bits per iteration and shortens the common normalization paths. The
unit uses 1,119 LUTs, 396 registers and two DSPs. The whole machine
uses 15,220 LUTs, 6,858 registers, 72.5 block RAMs, 64 UltraRAMs and
30 DSPs. Vivado routed all 35,645 nets with 0.004 ns setup and
0.002 ns hold slack across 38,501 endpoints.

In the standalone test of 1,836,504 operations, mean cycles after
start fell from 8.02 to 5.10 for addition, 6.16 to 5.30 for multiply,
31.01 to 17.22 for divide and 4.95 to 2.54 for integer to float.
Using the same binary32 Mesa library, changing just the floating-point
unit in Verilator raised the 400×400 glxgears result from 35.86 to
37.41 FPS over 12 frames. All four color and depth pairs matched.
These measurements use the simulated FPGA clock.

The next placement improves setup slack to 0.057 ns at the same
190 MHz. The CPU selects signed byte and halfword lanes before a load
returns. It also prepares a page hint while decoding a branch prefix.
L2 puts the possible write address on AXI while looking up the tag.
Only a store that needs the bus raises AWVALID. Vivado routed 35,641
nets with 0.002 ns hold slack across 38,505 endpoints, using 15,228
LUTs and 6,842 registers. RAM and DSP use stayed the same. Verilator
checks the selected lanes against the original load extension on every
completed access. The [FR8 desktop tests](#fr8-desktop-on-the-kv260)
used this placement on the board.

The 190 MHz board build at `920a4dd2` lets a load use the other L1
RAM port while a copy writes its destination. A fetch can reuse the
previously read instruction word if its index and tag still match.
The cache retries a load that collides with the write. The ARM window
uses a separate store completion signal to keep the load tag check off
the AXI write handshake. Vivado met timing at all 23,577 setup and hold
endpoints. The tightest setup path runs from the core's saved PC to
the enable for the forwarding offset.

The scalar 190 MHz build uses the RTL at `d3b08116` with the Linux defaults
above. Vivado reports a 190.000 MHz clock and constrained all 23,380
internal setup endpoints. The longest setup path runs from the L1 tag
RAM to a data TLB valid bit. This build passed routing, bitstream
generation and simulation. It hasn't run on the board.

The paired build adds early L1 miss submission and uses both halves of
each aligned fetch. Vivado constrained all 23,492 internal setup endpoints.
The longest setup path runs from an L1 tag RAM to the fetch queue enable.
This build also passed routing and bitstream generation and hasn't run
on the board. In Verilator, booting Linux, running three BusyBox pipelines
and powering off took 97,234,887 clocks. The scalar build took 100,780,404
clocks with the same kernel, disk and inputs. The two runs produced the
same gzip and sorted strings checksums and counted 13,054 lines. Both
finished with zero AXI errors.

The 140 MHz design met timing before the post-route pass with +0.209 ns
setup and +0.010 ns hold slack. After optimization the slowest setup path
runs from an L1 data RAM to the write enable for a TLB entry's ASID.
All 25,344 internal timing endpoints are constrained. Vivado flags three
LUT-driven asynchronous resets in the AXI width converter's FIFOs
(`LUTAR-1`) and advises fixing the MMCM location (`CLKC-56`).

In the 130 MHz build, a stack probe compared two page numbers before
the MMU saw its address. The core now probes the last word directly and
computes the precise fault address separately. It also selects the next
fetch address while checking for faults. An exception cancels the request.

In the 140 MHz build the ARM's register and RAM window ports shared a
128-to-32-bit converter and a 32-bit AXI Interconnect in area mode.
The L2 had its own 128-bit port to DDR.

With the ELF image, `mmutest-elf` and 256 MiB of RAM, the original and
140 MHz designs printed identical logs in Verilator at 140 MHz. Both
passed 42 checks and powered off after 571,613,913 clocks with zero AXI
errors. This comparison covers the core, MMU and caches. It doesn't
measure ARM access latency through the interconnect.

```sh
A=linux/artifacts/kv260-mmu
make -C kv260 linux-test
kv260/tools/mmu-test.py --disk "$A/linux.img" --mmutest "$A/mmutest-elf" \
    --no-compilers --emulator kv260/build/linux-test --ram 256 --timeout 5400
```

### Copy performance

At 140 MHz in Verilator, copying 128 KiB with aligned 4 KiB calls to
musl memcpy took 0.842 ms, down from 1.665 ms. The kernel batches four
words per user copy and counts completed stores on a fault. The BusyBox
1 MiB dd and md5sum pipeline went from 311 ms to 258 ms. The
[copy benchmark](../linux/musl/bench/README.md) includes the commands,
alignment cases and exact guest timings.

On the KV260, the complete change from the 130 MHz system to the
140 MHz system cut the same aligned copy from 1.792 ms to 0.839 ms.
The MD5 pipeline took 256 ms, down from 328 ms, with a matching digest.
The 190 MHz board build took 0.117 ms for the aligned copy and 103 ms
for that pipeline. Both the KV260 and Verilator passed all 65 MMU
checks and the musl suite with zero AXI errors.
The [board comparison](../linux/musl/bench/README.md#kv260-hardware)
includes the kernel and library changes as well as the clock increase.

The ARM daemon uses aligned 128-bit loads and stores for the guest RAM
window. AArch64 LDR and STR on a Q register use the full HPM0 width.
At the edges the daemon uses aligned 8, 4, 2 or 1 byte transfers.
A 16-bit ring index takes one transfer.

The current design keeps the 128-bit AXI4 path through the interconnect
to both targets. Each RAM beat addresses one 16-byte L1 line. Partial
writes select byte lanes in that line. The window leaves a pending
`copy.w` source intact. The control block serializes the addressed
32-bit registers within each beat, so the daemon can keep its existing
32-bit register accesses. Each read side effect happens once even if
the ARM stalls. The [virtio block test](../linux/musl/bench/README.md#virtio-block-io)
measures the change in Verilator.

The RAM window can start the next access as the previous one completes.
It buffers incoming write beats and reserves room for read replies
before issuing them. If the ARM pauses a read, the FIFO holds the data
and `RLAST` stays with the same beat. Masked writes advance the burst
address without touching the cache. The write response waits for the
final store to finish.

`make -C kv260 test-window` times a 4 KiB page already in L1 with both
linear and scattered RAM. In Verilator, a 256-beat burst went from
516 to 261 clocks for writes and from 769 to 259 for reads, including
address and response handshakes. This measures the fabric with the
AXI initiator ready every clock. The board rates below also include
the ARM, the interconnect and cache misses.

With both AXI4 targets on the same crossbar and a 128 KiB L1, the two
185 MHz Vivado builds gave these post-route results. The 32-bit version
used a shared width converter. Both builds used the same C33 core and MMU.

| Crossbar width | LUTs | Registers | Setup slack | Hold slack |
| --- | ---: | ---: | ---: | ---: |
| 32 bits | 9,442 | 5,728 | +0.230 ns | +0.002 ns |
| 128 bits | 8,778 | 5,306 | +0.194 ns | +0.021 ns |

The following board measurements used the earlier bridge that split
each 128-bit transfer into four 32-bit beats.

| ARM access width | Write 1.5 MiB | Read 1.5 MiB |
| --- | ---: | ---: |
| 32 bits | 23.91 ms | 76.67 ms |
| 64 bits | 16.85 ms | 53.91 ms |
| 128 bits | 14.16 ms | 41.32 ms |

These are medians of three passes per width on the same board at
140 MHz. With the guest stopped, `window-bench` snapshots the first
1.5 MiB of guest RAM, writes back those bytes, reads them and checks
the data and AXI error count. This measures a contiguous transfer
through the caches. It excludes contention with a running guest and
the cost of SDL rendering.

Running the same 128-bit test immediately before and after the
190 MHz upgrade gave median write times of 14.247 and 3.669 ms and
read times of 41.232 and 21.849 ms. The new design keeps all 128 bits
through the crossbar.

Run `make -C kv260 test-window` to check the ARM helpers and the
Verilated window separately. To repeat the hardware measurement, leave
the C33 Linux design loaded and stop the guest before running these
commands on the board. Keep the guest stopped until the test exits.

```sh
make -C kv260/arm window-bench
sudo kv260/arm/window-bench
```

#### Offloading reads from the C33

The ARM module can request one 128-bit ZynqMP DMA channel for the
Linux machine. `WIKIREADER_IOC_READ_WINDOW` reads through the fabric
window so it sees the same cached bytes as the CPU. The ioctl accepts
a guest RAM offset, a size up to 64 KiB and a user buffer. It checks the
range, alignment and forwarding state. The engine writes to a private
kernel buffer. The driver checks a second DMA descriptor's completion
marker and the fabric's AXI error register before copying to userspace.

`c33-linuxd` uses this path for aligned reads of 16–64 KiB, including
large guest disk writes and the SDL display slices. A missing channel
or older driver selects CPU copies. Short reads and writes into the
guest use the ARM CPU. The board's `-o` scanout doesn't need a copy.

With the same precautions as above, `sudo kv260/arm/window-bench --dma`
also checks invalid requests, writes a test pattern, verifies DMA reads
and restores the saved bytes. On the 190 MHz, 3 GiB board with a 1 MiB
L2, a 1.5 MiB read in 64 KiB calls took 6.73–7.98 ms over three passes.
The CPU's 128-bit loop took 21.77–21.85 ms. The [block I/O
test](../linux/musl/bench/README.md#virtio-block-io) includes the running
guest and disk backend.

#### Keeping the desktop responsive during disk I/O

On hardware with the hold bit, `c33-linuxd` gives disk flushes to an
ARM worker. The main thread can keep servicing the console, keyboard,
mouse, network and other MMIO requests while the SD card finishes the
flush. C33 Linux owns the filesystem, block driver and queues.
Only the daemon's main thread accesses the fabric window, including
the DMA path for writes to the image.

The worker handles one chunk of up to 64 KiB at a time. A flush waits
for earlier writes and completes after the backing file's `fsync`.
Disabling the queue or resetting the device discards any late response.
The worker finishes its private file operation before new work starts.
It can't write to descriptors the guest has reused.

Both `c33-linuxd` and `wremu-kv260` accept these options. The daemon
defaults to `flush`, which keeps cached 4 KiB transfers on the main
thread. The emulator defaults to `inline`. The daemon falls back to
`inline` if it can't start the worker or the fabric lacks the hold
bit. Verilator keeps file operations inline for repeatable cycle counts.

| Option | Main device thread | File worker |
| --- | --- | --- |
| `-B inline` | Reads, writes and flushes | Off |
| `-B flush` | Reads and writes | Flushes |
| `-B worker` | Guest buffer copies and completions | Reads, writes and flushes |

`make -C kv260 test-blk` checks split descriptors, multiple chunks,
flush ordering, queue reuse, readback and error handling. See the
[timer wakeup benchmark](../linux/musl/bench/README.md#timer-wakeups-during-flushes)
for measuring responsiveness separately from throughput.

### On the board

The module parameter `ram_mib` sets the guest RAM in whole MiB, from 16
to 3,072. It defaults to 256 for compatibility. The daemon `c33-linuxd`
loads the kernel, serves the devices and makes the terminal the C33's
console.

```sh
cd arm && make && sudo make install-c33-linux C33_BITSTREAM=../kv260-c33-linux.bit.bin
sudo xmutil unloadapp
sudo xmutil loadapp kv260-c33-linux
sudo c33-linuxd -x -k vmlinux -d kv260.dtb -b root.img
```

`-t TAP` connects the network device to an existing TAP interface with
[TCP segmentation](#tcp-segmentation-on-linux-tap) where available.

#### Temperature and fan speed

Ubuntu on the ARM monitors the K26 and runs `fancontrol`. From the
project root, sample the sensors over SSH without changing the fan
speed. A single reading is the default.

```sh
ssh ubuntu@kv260 python3 - --count 12 --interval 5 < kv260/tools/board-thermals.py
ssh ubuntu@kv260 'systemctl is-active fancontrol && cat /etc/fancontrol'
ssh ubuntu@kv260 'sudo cat /sys/kernel/debug/pwm'
```

The temperatures are the low-power and full-power domains of the
processing system and the programmable logic, in °C. The last column
is SOM power in watts. The [pwm-fan driver](https://docs.kernel.org/hwmon/pwm-fan.html)
reports the **requested PWM duty** on a scale of 0–255. The RPM column
stays empty on our board because the driver doesn't expose a tachometer.
`sudo xmutil xlnx_platformstats -p` on Ubuntu also shows temperatures
and supply measurements.

Our Ubuntu 24.04 image samples `ams/temp1_input` every five seconds
and averages four samples. It requests 15/255 (5.9%) up to 35 °C
and ramps up to 255/255 at 45 °C. At the low end, the kernel reports
2,353 ns of duty on `pwm-2` of `ff110000.timer`. A low request can
coexist with a loud fan if the loaded FPGA design doesn't route the
PWM signal to the connector.

The [K26 fan connection](https://xilinx-wiki.atlassian.net/wiki/pages/viewpage.action?pageId=2459172876)
runs through the programmable logic. Loading a custom bitstream
replaces the starter kit's wiring. In both designs, [fan.tcl](fpga/fan.tcl)
selects bit 2 of the PS TTC0 waveform bus and sends it directly to
[HDA20 on pin A12](fpga/fan.xdc). The WikiReader connects it in the
block design. The Linux build routes just this net after optimizing
the CPU so the extra pin doesn't change the 190 MHz placement.
Ubuntu's device tree selects the 40 µs period (25 kHz) and polarity.
Fan control works independently of the guest while the design is loaded.

#### Giving the C33 Linux desktop 3 GiB

Use the block map bitstream, its matching 4 GiB window overlay, the
current driver and daemon, and the MMU kernel built with
`linux/kv260-mmu.config` (`CONFIG_HIGHMEM=y`). The loader moves the
device tree and framebuffer to the new top of RAM. The same root disk
works at every size. The ARM boot partition and `cma=800M` stay as
shipped.

With these pieces installed and `kv260-machine` managing the C33, set a
persistent size on Ubuntu. Close guest applications and end the X session
first so the guest can unmount its disk. Stop the daemon before unloading
the design to release the display and all mappings.

~~~sh
echo 'options wikireader_kv260 ram_mib=3072' | sudo tee /etc/modprobe.d/kv260-c33-ram.conf
sudo systemctl stop kv260-machine
sudo xmutil unloadapp
sudo udevadm settle
sudo modprobe -r wikireader_kv260
sudo modprobe wikireader_kv260
sudo xmutil loadapp kv260-c33-linux
sudo udevadm settle
sudo test -c /dev/c33-linux && sudo systemctl start kv260-machine
sudo dmesg | grep wikireader-kv260 | tail
grep -E 'MemAvailable|CmaFree' /proc/meminfo
~~~

A normal Ubuntu reboot also picks up the setting. Restarting the
daemon alone keeps the existing allocation. To give more memory back to
Ubuntu, repeat with a smaller value such as 2560. The driver checks for
at least 256 MiB of estimated ARM headroom before a block allocation.
If it can't meet the request it releases partial allocations, logs the
failure and leaves the device unbound.

On the 4 GiB board we tested, 3,072 MiB consisted of 9,472 DMA blocks
of 256 KiB plus a contiguous 704 MiB tail. The driver takes the tail
from coherent memory, trying smaller sizes down to 2 MiB if needed.
Only this tail supports dma-buf export. Direct scanout needs at least
2 MiB in this tail at 1024×768 or 4 MiB at 1920×1080. Up to 512 MiB and
on older bitstreams the driver uses one contiguous allocation. Older
bitstreams also have a 2 GiB window limit.

After an Ubuntu reboot, Xorg, Fluxbox and xterm were running at 190 MHz.
The guest reported `MemTotal: 3112412 kB` and `HighTotal: 1308664 kB`.
Ubuntu reported 408 MiB available. On a disposable guest disk,
`ram-test 3072 2944`, the MMU and musl suites and the X tile benchmark
passed with zero AXI errors. The median 128-bit window times were
3.684 ms to write and 21.778 ms to read 1.5 MiB.

`tools/board-net-setup.sh` creates the network on the board: the TAP
interface `c33tap0` of the NetworkManager connection `c33`, with a DHCP and
DNS server, IPv6 router advertisements, and translation of the addresses of
the guest for both protocols. IPv6 uses a private prefix, for routers that
delegate none. The connection is started by hand after a reboot of the
board, and `nmcli con down c33` stops it.

```sh
sudo kv260/tools/board-net-setup.sh
sudo nmcli con up c33
sudo c33-linuxd -x -t c33tap0 -k vmlinux -d kv260.dtb -b linux.img
```

The ELF image starts a DHCP client on `eth0` and has `ip`, `ifconfig`,
`route`, `ping`, `traceroute`, `nslookup` and `wget`, with IPv6. `wget`
fetches `https` pages without verifying certificates. `ntpd` keeps the time
while the network is up. The time zone is UTC unless a file in
`/etc/profile.d` sets `TZ`.

Dropbear serves ssh, scp and sftp. Only keys log in, and the image has none:
put a public key in `/root/.ssh/authorized_keys`, on the console or in the
image with debugfs. The host key is made at the first boot. The guest is
reached through the board:

```sh
ssh -J ubuntu@kv260 root@10.42.33.122
```

`tools/board-net-test.py` checks the date, the rate of the clock, the lease,
pings and transfers in both directions against the board, ssh, scp and IPv6,
and with `--internet` a name lookup, a page and an IPv6 ping:

```sh
sudo kv260/tools/board-net-test.py --disk linux.img --internet example.com
```

`startx` on the ELF image starts a color desktop on the 1024x768 display:
Fluxbox with a taskbar and a clock, a terminal, xeyes and xclock. A right
click on the background opens the menu, which has a calculator, glxgears,
the styles and Exit. The session is `/etc/X11/session` and the settings are
in `/root/.fluxbox`, both from `linux/buildroot/external/board/kv260`.
For outline dragging, uncheck **Settings → Opaque Window Moving** in
that menu. The default is to move the whole window.

Fluxbox on C33 converts one column of a vertical gradient, plus any
beveled edges, and asks Xorg to fill bands of equal color. The root
pixmap still covers the whole display. At 60 MHz in wremu, a warm
`fbsetroot` invocation for the default background fell from 1.462 to
0.392 seconds. The horizontal control took 1.500 and 1.505 seconds.
The hashes matched on plain, inverted, interlaced, raised and sunken
gradients, including both bevel styles.

When scaling a taskbar icon or its mask, Fluxbox on C33 builds an X
image and uploads it in one operation. If either output dimension
exceeds 1,024 or allocation fails, it draws individual points. A test
against the original nearest-neighbor sampler matched 7,893 pixels for
each of depths 1, 16, 24 and 32, including a 1,025-pixel-wide fallback.
In the 60 MHz emulator, 12 RGB565 resizes with a sync after each took
568 ms and 7,158 X requests before this change and 73 ms and 96
requests afterwards. The matching mask test took 586 ms and 64 ms.
These timings isolate resizing and exclude the large fallback case.

The taskbar and title bar now scale from the original icon pixmap
when the source and destination depths match. This also saves the
geometry query and temporary server copy that previously preceded
each resize. Fluxbox steps the source coordinates once per row and
column, then writes the RGB565 and one-bit images in scanline order.
The other layouts keep Xlib's pixel accessors. A second test compared
15,257 output pixels per depth, checked the original pixmap after
each resize and checked conversion from a mask to screen depth.

In a 190 MHz RTL run, timing the copy together with the same 12
resizes and syncs reduced the X request count from 156 to 84 at
each depth. The depth-one masks took 20.81 ms before the change
and 11.70 ms afterward. The RGB565 icons took 23.84 and 13.24 ms.
The 24-bit and 32-bit tests each went from about 27 to 19 ms.

Run `DISPLAY=:0 ./window-check --background` to hash all 786,432
RGB565 pixels of the published root pixmap. Windows can cover it.
The default blue gradient gives `pixels=2aa52dc5`. To reproduce it
in a test session, run
`fbsetroot -gradient vertical -from '#17324d' -to '#5f93b8'`.

On the US keymap, press **Shift+Menu**, release both keys, then type
**' e** for é, **o c** for © or **- - -** for an em dash in an
application that uses the X input method. Menu by itself still opens
a context menu where the application supports it. The keymap keeps
Right Alt. Dillo accepts composed text in its location field.

Buildroot keeps the C and UTF-8 tables but prunes Xlib's Compose
index. The KV260 overlay restores those two entries. The Xorg package
uses the host Xlib already built for xkbcomp to compile the full UTF-8
table. It repacks the two native-width KeySyms in each record for C33.
The 300,328-byte result matched the cache from the target Xlib under
qemu-c33 byte for byte. At the first X session of each boot, `startx`
copies it to Xlib's global cache in tmpfs. Xlib can also parse the text
directly, as it does if building as root or on a big-endian host skips
precompilation. Rebuild wr-xorg when updating the system table.

At 190 MHz on the board, opening the UTF-8 input method took about
2 ms from cache and 493 ms from text. Dillo's ordinary location-field
typing took about 4.1 ms per character with either the cache enabled
or the input method unavailable.

Fluxbox processes shutdown, restart, reload and child notifications in
its event loop. A nonblocking pipe wakes the X connection wait. This
keeps Xlib and C++ cleanup out of the signal handler, which could
interrupt a thread while it held a library lock. On restart the manager
cancels the two-second shutdown alarm before running its replacement.

On the board, ten fresh sessions exited cleanly after TERM, INT, HUP,
reload, restart, a burst of CHLD and USR2, or a reload followed
immediately by TERM. Both restarts kept the X server and manager PID.
The gradient also matched all 11,200 test pixels before and after a
restart of the installed manager.

Web in the menu is the Dillo browser, with HTML, CSS, images and TLS 1.3 through
OpenSSL, and certificates verified against the Mozilla list. Dillo does not
run JavaScript. The home page is Hacker News, and cookies are kept until the
browser exits (`/root/.dillo`). On the board, the front page is on the
screen about 6 s after the start of the browser. The body of a page
is held back for up to 5 s until the style sheets have arrived. Layout takes about 35 ms per KB of HTML, so
a thread of 470 comments, 928 KB, takes about 35 s and is shown from the
top while it loads.

`-w` shows the framebuffer in an SDL window, and keys and the pointer in
the window go to the virtio keyboard and an absolute virtio pointer, so
the pointer in the guest follows the pointer on the host. The framebuffer is copied through the
window port 16 rows at a time between services of the machine, under the
hold bit, once every 100 ms, and the window is redrawn when the copy has
changed. A whole copy passes through the caches of the machine. From a
Mac, over ssh as for the WikiReader:

```sh
ssh -t -C -Y ubuntu@kv260 'cd c33-linux && sudo --preserve-env=DISPLAY \
	XAUTHORITY=$HOME/.Xauthority SDL_RENDER_DRIVER=software \
	SDL_FRAMEBUFFER_ACCELERATION=0 LD_PRELOAD=/usr/local/lib/wikireader-noshm.so \
	c33-linuxd -x -w -k vmlinux -d kv260.dtb -b root.img'
```

`-o` shows the framebuffer on the display output of the board instead: the
HDMI and DisplayPort connectors, both driven by the PS DisplayPort
controller through the splitter on the carrier card. The daemon sets the
write-through range to the framebuffer, exports that part of guest RAM
from the driver as a dma-buf (`WIKIREADER_IOC_DMABUF`,
`arm/driver/wikireader-kv260.h`), imports it into `/dev/dri/card0` and
sets 1024x768 on the first connected output, with the r5g6b5 format of the
guest framebuffer on the graphics layer. Xorg draws in software on
the C33, normally [straight into the framebuffer](#direct-scanout).
With an ordinary DRM buffer, the guest's simpledrm driver copies damaged
regions on `drmModeDirtyFB`. The controller scans the framebuffer at the
refresh rate. The ARM doesn't copy frames.

Use `-H` in place of `-o` for 1920×1080, or set `C33_DISPLAY=1080p`
in `/etc/default/kv260-machine` for the next desktop start. Remove the
setting to return to 1024×768. If the carrier doesn't report a 1080p
mode, `-H` requests standard 1080p60 timings. The board and Xorg both
ran at 1920×1080 with direct RGB565 scanout and a 3,840-byte stride.
The loader reserves the top 4 MiB for the framebuffer and puts the
device tree 6 MiB below the top of RAM. The MMU kernel maps the last
partial page inside that reservation.

Every USB keyboard and mouse on the board is grabbed and becomes the
virtio keyboard and mouse, including devices plugged in later. On exit
the output goes back to the console.

For `-o`, the daemon forwards the first motion after idle immediately,
then sums completed relative X/Y reports for up to 8 ms. A poll timeout
delivers the last movement even if the mouse stops. Button, wheel and
key events flush pending motion first. The SDL window uses an absolute
pointer and doesn't go through this code. Run `make -C kv260/arm test-motion`
on Linux to check the deltas, timing and event order.

On the 190 MHz board, a virtual mouse on the ARM replayed 17 alternating
100 ms strokes of 96 counts each at 1,000 reports/s into evdev. With a
768×480 client on the Fluxbox desktop, the last window position reached
the test client 1,083 and 1,291 ms after the replay ended. Changing
only the daemon cut this to 66 and 163 ms in two runs. These are guest
event times. Pointer acceleration varies with delivery time, and scanout
can trail the events.

```sh
sudo c33-linuxd -x -o -k vmlinux -d kv260.dtb -b root.img
```

### Start at power-on

`arm/kv260-machine` starts one of the two machines at power-on, from a systemd
unit, and switches between them. Install both designs first, set the paths
of the images in `/etc/default/kv260-machine`, and select a machine:

```sh
cd arm && sudo make install-machine
sudo kv260-machine c33          # or wikireader; now and at power-on
sudo kv260-machine console      # the serial console; Ctrl-b d leaves it
sudo kv260-machine stop         # until the next power-on
```

It loads the design, starts the network connection `c33`, and uses the
display output when a display is connected at that time; a display connected
later is used after the machine is started again. After some warm reboots the
USB hub of the carrier card is absent, and the script then binds the USB
host controller again. A stop, a switch or a reboot of the board
shuts the C33 Linux machine down first, from the shell on its serial
console. The console output is in the journal, under `kv260-console`.

In the ELF image, the desktop starts at boot when `/etc/X11/autostart`
exists.

A deadlocked fabric stops the ARM cores as well, and both ssh and the
serial console go dead. The hardware watchdog of the full-power domain,
fed by systemd, then resets the board, and a kernel panic reboots it
after 10 s:

```sh
sudo mkdir -p /etc/systemd/system.conf.d
printf '[Manager]\nRuntimeWatchdogSec=30s\n' | sudo tee /etc/systemd/system.conf.d/watchdog.conf
echo kernel.panic=10 | sudo tee /etc/sysctl.d/90-panic-reboot.conf
sudo reboot
```

After a forced deadlock, the first-stage boot loader starts about 25 s
later and ssh answers again after about 90 s.

The MMU test runs on the board from a checkout holding
`linux/artifacts/kv260-mmu/` and `linux/cc-tests/`, with e2fsprogs
installed, and passes on the daemon's power-off line:

```sh
sudo kv260/tools/mmu-test.py --disk root.img --emulator /usr/local/bin/c33-linuxd
```
