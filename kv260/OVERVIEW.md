# From WikiReader to a C33 Linux workstation

*Board results through December 24, 2026 · Quad build December 25, 2026*

We took the processor architecture of a $99 offline Wikipedia reader and
turned it into a **190 MHz, 3 GiB, 1080p Linux workstation** running on our
own implementation of the processor. The board runs a single C33 core.
We've also built a [four-core version](SMP.md) and tested it in simulation.

The part that makes this fun is how much of the computer we can change.
We can design an instruction, implement it in SystemVerilog, teach GCC to
use it, and measure what it does for a real Linux application on the board.

## The machine

| Feature | Original WikiReader | Our AMD Kria KV260 |
| --- | --- | --- |
| CPU | Epson S1C33E07 | Our extended C33 soft core |
| CPU clock | 60 MHz | **190 MHz** |
| RAM | 16 or 32 MiB | **3 GiB of DDR4** |
| Memory management unit | None | Sv32 |
| Floating point | Software | Hardware single precision |
| L1 cache | — | 128 KiB |
| L2 cache | — | 2 MiB |
| Display | 240×208 monochrome | **1920×1080 RGB565 at 60 Hz** |
| Operating system | WikiReader firmware | Linux 7.4-rc6 |
| Desktop | — | Xorg, Fluxbox, Mesa, Dillo, xterm |

The KV260 can also load a separate 140 MHz FPGA design that runs the
original WikiReader firmware and card software unchanged. That gives us
both a [compatible WikiReader](README.md#the-wikireader) and an
[extended C33 Linux machine](README.md#the-c33-linux-machine) on one board.

## What we've built

### A processor architecture

We implemented the C33 in SystemVerilog, then extended the architecture
beyond what Epson originally shipped.

- Pipelined execution, branch prediction and instruction pairing
- Virtual memory, user and supervisor modes, and page faults
- Load-linked and store-conditional instructions for atomic operations
  and threading
- Hardware integer division, single-precision floating-point arithmetic
  and conversions
- Instructions for memory copies, fills, alignment, pixel blending and
  RGB565 packing
- A two-level cache hierarchy backed by DDR4

The processor runs at 190 MHz while the interval timers keep their
original 60 MHz rate. Linux reports both in `/proc/cpuinfo`. Its delay
calibration counts timer ticks, which is why `BogoMIPS` still reads 120.

See the [CPU implementation](../rtl/c33_core.sv), [floating-point
unit](../rtl/c33_float.sv), [MMU and instruction extensions](MMU.md)
and [clock notes](README.md#cpu-and-timer-clocks).

### A software platform

We've built or ported the tools and software that make the processor useful.

- Modern GCC and binutils, plus LLVM and Clang support
- A full-system C33 software emulator and a Verilator simulation of the
  FPGA machine
- A Linux architecture port with MMU and no-MMU configurations
- An ELF ABI with dynamic linking, thread-local storage and musl libc
- Buildroot integration for producing a bootable system
- Xorg, Pixman, FreeType, Xft, Fluxbox, Mesa and desktop applications

We can work at every level from instruction encoding to how Dillo paints
text. The emulator lets us test software quickly. Verilator lets us study
the actual hardware design cycle by cycle. The KV260 tells us how those
changes feel with a real keyboard, mouse and monitor.

The [GNU toolchain](../host-tools/toolchain-c33/README.md),
[Linux port](../linux/README.md) and [desktop tests](README.md#x11-tests)
have their own build and test notes.

## How the desktop works

~~~text
                  C33 Linux
         ┌──────────────────────────┐
         │ Dillo · xterm · OpenGL   │
         │ Fluxbox · Xorg · Mesa    │
         │ musl · Linux kernel      │
         └────────────┬─────────────┘
                      │
         ┌────────────┴─────────────┐
   FPGA  │ Our 190 MHz C33 CPU      │
         │ MMU · FPU · Pixel ops    │
         │ 128 KiB L1 · 2 MiB L2    │
         └────────────┬─────────────┘
                      │
                 3 GiB DDR4
              ┌───────┴────────┐
              │                │
         Framebuffer      Virtio queues
              │                │
        Display engine     ARM Ubuntu
              │            ├─ Disk
          HDMI / DP        ├─ Network
           1080p60         ├─ Keyboard and mouse
                           └─ Entropy
~~~

Opening Hacker News in Dillo is a good way to see who does what.

1. The ARM side passes network traffic through a TAP interface. C33 Linux
   owns the sockets, TCP/IP stack and filesystem.
2. Dillo runs on the C33, parses the HTML and lays out the page.
3. FLTK, Xft, Xorg and Pixman rasterize text, blend pixels and draw the
   window on the C33.
4. Xorg writes directly into the RGB565 framebuffer in guest RAM. The
   FPGA writes that memory range through to DDR4.
5. The board's display controller reads those pixels continuously for
   HDMI or DisplayPort. The ARM CPU doesn't copy each frame.

When you drag the window, Ubuntu forwards USB input. Libinput, Xorg and
Fluxbox on the C33 decide how the window moves and update the pixels.
Even Mesa's software OpenGL renderer runs on the C33 and uses our hardware
floating-point instructions.

The ARM still plays an important role. Ubuntu loads the FPGA and kernel,
allocates the guest's RAM, sets the display mode, supplies the wall clock
at boot and handles the serial console. It provides five virtio devices
for disk, network, keyboard, mouse and random data. Graphics don't go
through virtio.

See [where the desktop runs](README.md#where-the-desktop-runs) or open
the [interactive hardware map](../linux/artifacts/kv260-mmu/fr8-190/hardware.html)
in the local build archive. The map predates the 1080p upgrade and shows
the paths through the machine for individual operations.

## How fast is it?

These are measurements from the physical board. The first four rows
compare the previous OC8 desktop with the newer FR8 desktop at the same
190 MHz CPU clock and 3 GiB RAM. The last two rows measure separate
changes to the display path and the musl dynamic loader.

| Workload | Earlier | Optimized |
| --- | ---: | ---: |
| OpenGL gears, 400×400, 48 frames | 10.47 FPS | **37.17 FPS** |
| Dillo first content, local page with 480 comments | 1.211 s | **1.052 s** |
| Dillo last visible update on that page | 5.995 s | **5.090 s** |
| Dillo Page Down | 36.94 ms | **33.41 ms** |
| Last window position update after mouse release | 47–129 ms | **8.5–10.6 ms** |
| Seven process startup benchmarks combined | 204.49 ms | **185.56 ms** |

The OpenGL test rendered the same four reference color and depth pairs
on both systems. The Dillo launch was warm and excluded network delay.
The drag test measured when the client saw the last position change at
125 Hz input. It didn't measure the monitor's refresh or physical input
latency. Direct scanout brought that delay down to 13–15 ms, then the
2 MiB L2 and read-ahead brought it down to 8.5–10.6 ms.

Other results from the board include these milestones.

- **841 MiB/s** for a 1 MiB `memcpy`, with a median time of 1.189 ms
- **2.291 ms** to copy a 1024×768 pixmap to the display buffer
- **104–111 ms** to display 300 lines of plain text in xterm
- **71 of 71 MMU checks passed**, along with the musl regression suite

These measurements used the **1024×768 desktop**. The current 1080p
desktop has 2.64 times as many pixels. We confirmed direct scanout at
1920×1080 with a 3,840-byte stride. We haven't rerun the performance
suite at that resolution.

See the [board benchmarks](README.md#fr8-desktop-on-the-kv260) and
[direct scanout and window dragging results](README.md#direct-scanout).

## How much FPGA is left?

The deployed 190 MHz design with fan control uses the following resources.

| Resource | Used | Available | Utilization |
| --- | ---: | ---: | ---: |
| LUTs | 15,228 | 117,120 | **13.0%** |
| Registers | 6,842 | 234,240 | **2.9%** |
| DSP slices | 30 | 1,248 | **2.4%** |
| Block RAM tiles | 72.5 | 144 | **50.3%** |
| UltraRAM blocks | 64 | 64 | **100%** |

That leaves 101,892 LUTs and 1,218 DSP slices. The L2 cache occupies all
the UltraRAM. The design met timing at 190 MHz with 0.056 ns of setup
slack and 0.002 ns of hold slack. Future additions have plenty of logic
available, but they'll need to fit the timing and memory bandwidth budget.

The [CPU performance notes](PERFORMANCE.md) track the newer core's
second execution lane, branch prediction and cache changes. They list
simulator measurements and routed FPGA builds separately from the
deployed desktop.

## Where we are today

The board starts a networked Linux desktop with persistent storage, USB
keyboard and mouse, hardware arithmetic, automatic cooling and a
**1920×1080 display at 60 Hz**. The fan is back under Ubuntu's automatic
control through a dedicated connection from the ARM timer to the physical
fan pin. It works independently of the C33 desktop.

The board setup is documented in [Start at power-on](README.md#start-at-power-on),
[Giving the C33 Linux desktop 3 GiB](README.md#giving-the-c33-linux-desktop-3-gib)
and [Temperature and fan speed](README.md#temperature-and-fan-speed).

## Four C33 cores on the same FPGA

The [155 MHz quad](SMP.md) uses 54,151 LUTs and passes FPGA timing.
In simulation one Linux kernel schedules processes across all four
C33 cores with 3 GiB of shared RAM. The ARM still handles the devices.
We have 62,969 LUTs and 44 block RAM tiles left. The private caches
and the 1 MiB L2 occupy all 64 UltraRAMs.

In Verilator, bringing all four CPUs online made a batch of four gzip
jobs **3.13× as fast** as running it on one CPU of the same machine.
The separate 165 MHz single-core design still wins a sequential mix
of shell commands by 8%. The [measurements](PERFORMANCE.md#four-c33-cpus)
show how much the result depends on the workload.

The functional emulator passed all nine desktop workloads at 1080p.
We haven't run the quad on the board yet. The [build and test
record](SMP.md#the-155-mhz-build) lists the completed checks and where
to find the firmware.

We've gone from reverse-engineering a discontinued handheld to designing
an extensible computer architecture and porting a full operating system
to it. And we can sit down in front of it and browse the web.
