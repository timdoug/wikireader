# From WikiReader to a C33 Linux workstation

We took the processor architecture of a $99 offline Wikipedia reader and
turned it into a **four-core, 160 MHz, 3 GiB, 1080p Linux workstation**
running on our own implementation of the processor.

The part that makes this fun is how much of the computer we can change.
We can design an instruction, implement it in SystemVerilog, teach GCC to
use it, and measure what it does for a real Linux application on the board.

## The machine

| Feature | Original WikiReader | Our AMD Kria KV260 |
| --- | --- | --- |
| CPU | Epson S1C33E07 | Four of our extended C33 soft cores |
| CPU clock | 60 MHz | **160 MHz** |
| RAM | 16 or 32 MiB | **3 GiB of DDR4** |
| Memory management unit | None | Sv32 |
| Floating point | Software | Hardware single and double precision |
| Vectors | None | Sixteen 128-bit registers |
| L1 cache | — | 128 KiB + 128 KiB per core |
| L2 cache | — | 1 MiB |
| Display | 240×208 monochrome | **1920×1080, 32-bit color, at 60 Hz** |
| Operating system | WikiReader firmware | Linux 7.4 |
| Desktop | — | Xorg, Fluxbox, Mesa, Dillo, xterm |

## What we've built

### A processor architecture

We implemented the C33 in SystemVerilog, then extended the architecture
beyond what Epson originally shipped.

- Pipelined execution, branch prediction and instruction pairing
- Virtual memory, user and supervisor modes, and page faults
- Load-linked and store-conditional instructions for atomic operations
  and threading
- Four coherent cores in one Linux kernel
- Hardware integer division, and single- and double-precision
  floating-point arithmetic and conversions
- Unaligned loads and stores
- 128-bit vectors of integers and floating-point values
- Instructions for memory copies, fills and arithmetic on packed pixels
- A two-level cache hierarchy backed by DDR4

The processors run at 160 MHz while the interval timers count at the
original 60 MHz. Linux reports both in `/proc/cpuinfo`. The delay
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
have separate build and test notes.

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
   FPGA  │ Four 160 MHz C33 CPUs    │
         │ MMU · FPU · Vectors      │
         │ 256 KiB L1 each · 1 MiB L2│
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

1. The ARM side passes network traffic through a TAP interface. The
   sockets, TCP/IP stack and filesystem run in C33 Linux.
2. Dillo runs on the C33, parses the HTML and lays out the page.
3. FLTK, Xft, Xorg and Pixman rasterize text, blend pixels and draw the
   window on the C33.
4. Xorg writes directly into the 32-bit framebuffer in guest RAM. The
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

See [where the desktop runs](README.md#where-the-desktop-runs).

## How fast is it?

With four CPUs online, a batch of four gzip jobs runs **3.32× as fast** as
on one CPU of the same machine. The [measurements](PERFORMANCE.md) list the
workloads and the commands that repeat them.

## Where we are today

The board starts a networked Linux desktop with persistent storage, USB
keyboard and mouse, hardware arithmetic, automatic cooling and a
**1920×1080 display at 60 Hz**. The fan is under the automatic control of
Ubuntu through a dedicated connection from the ARM timer to the physical
fan pin. It works independently of the C33 desktop.

The board setup is documented in [Start at power-on](README.md#start-at-power-on),
[Giving the C33 Linux desktop 3 GiB](README.md#giving-the-c33-linux-desktop-3-gib)
and [Temperature and fan speed](README.md#temperature-and-fan-speed).
[SMP.md](SMP.md#fpga-build) lists how much of the FPGA is in use.

We've gone from reverse-engineering a discontinued handheld to designing
an extensible computer architecture and porting a full operating system
to it. And we can sit down in front of it and browse the web.
