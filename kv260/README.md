# C33 on the AMD Kria KV260

A C33 Linux machine for the KV260 starter kit: four extended C33 cores in
the fabric at 160 MHz, up to 3 GiB of the DDR4 on the board as RAM, and disk,
network, input and entropy served by the ARM side as virtio-mmio devices.
The cores run one SMP kernel from the Linux source of the WikiReader, with
`linux/kv260.config` on top of `wikireader_defconfig`. The device tree is
`arch/c33/boot/dts/kv260.dts`.

- [MMU.md](MMU.md) specifies the extended core.
- [SMP.md](SMP.md) describes the four CPUs, the caches and the memory order.
- [PERFORMANCE.md](PERFORMANCE.md) has the measurements.
- [OVERVIEW.md](OVERVIEW.md) is an introduction to the whole system.

## Where the desktop runs

Open Dillo, load a page and drag the window. Each step uses a different part
of the board.

| Work | C33 Linux and the FPGA | ARM Linux and the fixed-function hardware |
| --- | --- | --- |
| Boot | The boot ROM enters the C33 kernel. It mounts the root disk, starts Xorg and runs the applications. | `c33-linuxd` loads the kernel and device tree, sets up guest RAM and starts the cores. |
| Read a page | Dillo handles HTTP and layout. The filesystem, sockets and TCP/IP run in C33 Linux. | Virtio block serves `linux.img`. Virtio net uses TAP and can offload [checksums](#network-checksums) and [TCP segmentation](#tcp-segmentation-on-linux-tap). |
| Paint | FLTK, Xft, Xorg and Pixman draw on the C33. [Mesa](#opengl-on-the-c33) also runs here. The cores have vector, pixel and floating-point instructions. | ARM Linux sets up the display mode. The display controller [reads the 32-bit surface](#direct-scanout) in DDR4 for HDMI or DisplayPort. |
| Move the window | Libinput, Xorg and Fluxbox handle input and move the saved window pixels. | The daemon reads USB input and sends virtio events. With `-o` it doesn't copy the frames. |
| Execute and wait | The cores, MMUs, caches, interrupt controller and interval timers run in [the fabric](#the-fabric). | The memory controller serves DDR4. The daemon supplies the boot time, virtio entropy and serial console. |

The [five virtio devices](#device-map) are block, network, keyboard,
mouse and RNG. Graphics operations don't go through virtio. An application can
redraw from memory without a round trip to an ARM process.

## Machine

The fabric holds copies of the S1C33E07 blocks used by the kernel, at their
S1C33E07 addresses: A0 RAM with the internal video RAM in area 0, the interrupt
controller, the 16-bit timers with the output of timer 0 wired to the external clock of
timer 5, the watchdog, the clock management unit and serial
channel 0.

The Linux fabric builds timer channels 0 and 5 for the clocksource,
2 for clock events and 3 for suspend wakeup. The KV260 device tree
doesn't enable clients on 1 and 4. Their channel registers read zero
and their compare outputs stay low.

### CPU and timer clocks

The four CPUs run at 160 MHz and the peripheral timers count at 60 MHz.
`CLOCK_HZ` selects another CPU clock for the simulator and the FPGA build.

In the C33 guest, `cat /proc/cpuinfo` shows both rates. `clock` is the
nominal core rate. The ARM daemon and Verilator read register `0x0048` and
fill in the `clock-frequency` of each CPU in the guest device tree before
boot. The software emulator reports the modeled CPU rate from the clock
management unit.

`timer clock` comes from the Linux timer driver. The clock management unit
selects 48 MHz divided by eight and multiplied by ten, and the FPGA enables
the timers at that 60 MHz rate: six ticks per 16 core cycles. Channels 0 and
5 form the 32-bit counter used for elapsed time and delays. Delay
calibration counts those ticks, so `BogoMIPS` is 120.00 at every core
clock. The ARM real-time clock supplies the date and time at boot.

To check both clocks, the active clocksource, the MMU mode and the online
CPUs, pass the expected CPU frequency in Hz to `tools/cpuinfo-test.py`. It
takes the options of `guest-run.py` and boots a temporary disk.

```sh
make -C emulator wremu-kv260
python3 kv260/tools/cpuinfo-test.py 60000000
make -C kv260 linux-test
python3 kv260/tools/cpuinfo-test.py 160000000 --emulator kv260/build/linux-test --ram 256
```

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
| top − 6 MiB (−10 MiB with `-H`) | device tree, placed by the loader | |
| top − 4 MiB (−8 MiB with `-H`) | XRGB8888 framebuffer, 1024×768 (1920×1080 with `-H`) | |

The loader places the segments of the kernel at the physical addresses and
the device tree 2 MiB below the framebuffer, sets the memory node of the tree
to the guest RAM and places the framebuffer at the top of RAM, then
starts CPU0 at the entry point with
`0xd00dfeed` in `%r6` and the tree's address in `%r7`
(`linux/overlay/Documentation/arch/c33/booting.rst`). The initramfs mounts
the `root=` device from the tree's command line, `/dev/vda`.

The RNG returns fresh bytes from the host's
[`getentropy`](https://man7.org/linux/man-pages/man3/getentropy.3.html)
for each request. The kernel's virtio-rng driver supplies them to Linux.
The host must be trusted to supply randomness. A failed request signals
that the device needs a reset. The image doesn't contain a fixed seed.

`make -C kv260 test-rng` checks descriptor handling and device errors.

### Network checksums

The sockets, TCP and IP run in C33 Linux. On the board, the ARM virtio-net
device offers to finish outgoing checksums (`VIRTIO_NET_F_CSUM`) and verify
incoming TCP and UDP over IPv4 and IPv6 (`VIRTIO_NET_F_GUEST_CSUM`).
The device works on the bytes it already copies between TAP and guest RAM.
It marks a received packet `DATA_VALID` only after checking its transport
checksum. C33 Linux handles fragments, IP options, IPv6 extension headers
and packets the device couldn't verify. A guest can turn off either feature.

`make -C kv260 test-net` exercises both directions through split queues.
To time the MMU image in wremu, first build the
[copy-bench timer](../linux/musl/bench/README.md). From the repository root,
run the following commands.

```sh
make -C emulator wremu-kv260
python3 kv260/tools/net-bench.py --bench kv260/build/copy/bench --bytes 1048579
```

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
separately for IPv4 and IPv6. The connections, including retransmission
and congestion control, stay in the network stack of C33 Linux.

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

Build the C33ext hardware or simulator, QEMU and software image together.
The [instruction set](MMU.md#8-extended-instructions) uses full register
fields and shares the SIMD registers with scalar FP. The
[calling convention](../host-tools/toolchain-c33/gcc/ABI.md#c33ext-scalar-floating-point)
passes floats and doubles in those registers and preserves `%v8` through
`%v11`. Stale objects can silently execute different instructions or read
the wrong arguments. The ELF core tag alone can't detect this. Classic
C33 binaries keep the Epson ABI.

Use fresh kernel and Buildroot build directories after an ISA change.
Rebuild the toolchains first, including their target runtimes. For Rust,
relink rustc against the rebuilt LLVM and rebuild the target standard
library. Start SpiderMonkey and Firefox with fresh object directories.
Re-register the static QEMU in the build VM with
`host-tools/qemu-c33/binfmt.sh` after rebuilding it.

To keep builds separate, set `WR_ARTIFACTS` in the build VM and
`WR_KV260` on the host to the same artifact directory.
`tools/guest-run.py`, `rust/test-mmu.py` and both browser and shell
`guest.sh` scripts take the kernel, device tree and root image from
there. The default directory is `linux/artifacts/kv260-mmu`.

```sh
# In the build VM, with the compiler of linux/toolchain-mmu.sh: the kernel
# and kv260.dtb into linux/artifacts/kv260-mmu, and mmutest.
C33_TOOLCHAIN_WORK=$HOME/wr-linux/toolchain-mmu \
WR_ARTIFACTS=$PWD/linux/artifacts/kv260-mmu \
WR_LINUX_BUILD=$HOME/wr-linux/linux-build-mmu \
WR_LINUX_CONFIG_FRAGMENT=$PWD/linux/kv260.config ./linux/build.sh
c33mmu-linux-musl-gcc -O2 -Wall -Wextra -pthread -o linux/artifacts/kv260-mmu/mmutest \
	kv260/tools/mmutest.c

# On the host.
make -C emulator wremu-kv260
emulator/wremu-kv260 -N -k linux/artifacts/kv260-mmu/vmlinux \
	-d linux/artifacts/kv260-mmu/kv260.dtb -b root.img
kv260/tools/mmu-test.py --disk root.img
kv260/tools/net-test.py --disk root.img
```

`root.img` is an ext4 system image such as `linux.img`, with
`/usr/bin/nettest` installed for the network test. The emulator writes to
it. On the console, Ctrl-] ends the run.

For a debug build, append `$PWD/linux/kv260-debug.config` to
`WR_LINUX_CONFIG_FRAGMENT` in a separate build directory. It enables
spinlock, mutex, per-CPU, high memory and atomic alignment checks. Inspect
`dmesg` after the tests.

The kernel is linked at `0x80000000` and loaded at `0x10040000`. It runs on
the extended core only. The MMU kernel also runs the FDPIC binaries of the
WikiReader: the TLS word at `0xfbc`, the signal return trampoline and the
`psrclr 4` atomic sequences are provided by the kernel (`MMU.md`, section 9).

The framebuffer node of the device tree points at reserved DDR through
`memory-region`, so simpledrm can use the RAM copy routines of the kernel to
update the display. The reservation keeps `no-map` to avoid a second linear
mapping.

`tools/mmu-test.py` installs `mmutest` and `linux/cc-tests/` in a copy of
the image with `debugfs` and boots the copy. It passes when four CPUs are
online, every check passes, TinyCC and PCC build and run every compiler
test, and the guest powers off. The checks cover user mode and the
interrupt flag after signal return and ptrace, user copies that fault part
way, page protection, unaligned loads and stores across lines and pages,
demand paging, copy-on-write after `fork`, per-process TLS, the vector
registers, every emulated atomic sequence, and four threads contending for
a counter and a mutex. `make -C emulator test-mmu` tests the CPU model of
the emulator alone, and `make -C rtl test-mmu` runs `rtl/mmu_test.S` and
`rtl/vector_test.S` on the RTL in lockstep with that model.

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
`--core-time` with `guest-run.py` for timing comparisons in wremu so the
guest timers count simulated clocks. The board driver sets the size on
hardware.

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

### X11 tests

`tools/x11-test.py` runs the X test of `linux/x11/run.py` on that image
with the modesetting driver of Xorg on simpledrm at 1024x768 and 32 bits
a pixel, and libinput on the virtio keyboard and mouse. It passes when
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
`guest-run.py` to match the 1920×1080 desktop on the board. Both
the emulator and the Linux RTL simulator accept this as `-H`. It reserves
8 MiB at the top of guest RAM and moves the device tree below it.
Rebuild the X11 tests for either resolution with `linux/x11/build.sh`.
The HD desktop benchmark checks the 7680-byte stride in Xorg and, for managed
windows, the pixels of the full-size Fluxbox background.

With `--only paint`, the client checks Pixman glyphs and translucent windows,
Xorg Render, Xft and shared images. `--only clip` exercises window moves
and fills with shaped clipping regions. `--only gears` checks four color
and depth hashes before timing 12 frames by default. These and the
terminal test run before the window manager. The other tests wait for
the normal desktop and check the blue background. `drag` moves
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
the KV260 palette and six-pixel terminal border in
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
Run it on a 24-bit display, or install it as `/tile` with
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
repeated visits to each position give identical pixels. The page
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
and samples that sum with room for rounding. This catches
missing images even when the alternate text scrolls normally.

Dillo keeps small opaque images in Xorg pixmaps through FLTK. The
pixmaps hold up to 65,536 pixels each, with a combined limit of
1,048,576 pixels and 256 images. A change to the source, scaled
buffer or tiled background drops its cached copy. While decoding,
the browser can keep drawing one row at a time. On the next redraw
the pixmap saves the upload to Xorg.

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

`pix-bench` checks the solid source, A8 mask and 32-bit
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

`pix-bench --windows` composites a source with an alpha channel at
several offsets, with rows in both directions, and compares every
channel with the reference.

For wide spans, Pixman uses `fill.w` for aligned lines, with scalar
edges. The loop fills up to 64 words per pass and joins adjacent
rows that occupy the whole stride. `pix-bench --fills` checks widths,
alignments and padding, times six fills after warmup and checks the
final image. At 190 MHz in Verilator the 1024×768 fill takes 2.46 ms.

The 32-bit paths and combiners in Pixman use `mul8x4` and `addsat.b`
through the macros in `pixman-combine32.h`. For opaque text, the loop
reads four mask bytes at a time, skips empty groups and stores solid
groups without reading them. For disjoint, left-to-right A8 glyphs with
a solid source and matching coordinates, Pixman draws straight into the
32-bit destination. Combining marks, overlapping boxes and runs clipped
by the mask still use a temporary mask.

Dillo grows short vectors geometrically and keeps up to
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
pixel hashes before and after the change. With Present, xeyes used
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
`linux/x11/build.sh` includes `drm-bench`. It sets a 1024×768 XRGB8888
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
`desktop-bench.py --only gears` gives 16.8 FPS.
All eight hashes are the same.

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
driver. With the software renderer, simpledrm and the native XRGB8888
mode, Xorg can use the reserved display memory as its front buffer.
Kernel patch 0054 gives the privileged DRM master one GEM object
covering the visible pages. It can't be exported, mapped privately or
reissued while a mapping still exists. Ordinary dumb buffers keep their
own storage. For a busy surface Xorg automatically uses the ordinary
path. The single live surface can tear during refresh.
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

## The fabric

`rtl/kv260_c33_linux.sv` is the machine in the fabric: the four cores with
the translation units and private caches (`rtl/kv260_smp.sv`), the
S1C33E07 blocks of `rtl/kv260_linux_io.sv`, the internal RAM in block RAM, a
boot ROM (`rtl/linux_boot.S`), and the guest RAM in the PS DDR through the
second-level cache (`rtl/kv260_l2.sv`). [SMP.md](SMP.md#memory-and-ordering)
describes the caches and the order of memory accesses. Accesses to
`0x00400000-0x004fffff` wait in a one-entry slot for the ARM, which serves
the virtio devices and the power register with the code of `virtio/`. The
ARM reaches guest RAM through a window port whose accesses pass through the
caches, so the virtio copies read and write the data the cores use.

The serial registers of the guest and the console ports of the ARM share
byte queues. The baud registers read back, but the link runs at the pace of
the consumers. Each new receive byte raises the guest interrupt. TX-ready
and input-full stop either writer when the queue fills.
`make -C kv260 test-console` checks the queues, interrupt events, clock
gating and backpressure across pointer wraps.

The L2 is 1 MiB in UltraRAM: four ways of 4,096 sets of 64-byte lines. A
miss on the first line of an aligned 128-byte pair fetches both lines in
one burst, and descending reads are recognized on the second line. The
extra line can replace only an invalid or clean way.

The ARM window at `0x400000000` spans 4 GiB. The driver maps only the
assigned RAM. In linear mode the L2 adds the offset to a single DMA base.
In block mode a table translates each 256 KiB guest block to an aligned
36-bit DMA address in either PS DDR bank. With the cores stopped, write 0
at `0x5c`, append all 16,384 DMA frame numbers (address bits 35 through 18)
at `0x60`, check the count there, then write 1 at `0x5c`. The upper three
bytes there read as `MAP`. Bit zero stays clear until the table is
complete. The driver points unused entries into the guest allocation. The
guest size in MiB at `0x50` independently bounds core accesses.

A load already in the forwarding slot holds the data port until the ARM
answers. Waiting for the window at that point would deadlock. Before a RAM
copy or disk completion the daemon sets the hold bit (bit 5 of the control
register) and checks the slot. If the slot is occupied, the daemon releases
the hold and answers the request first. The daemon can also use the window
while handling a forwarded store, since that store has already released the
data port.

The L2 writes back, so stores from the guest reach the PS DDR late.
Registers `0x54` and `0x58` give a range of guest RAM that the cache writes
through: each store goes to memory as one AXI beat with the byte strobes, a
cached copy of the line is updated without being marked dirty, and a miss
does not allocate a line. With the framebuffer in the range, the PS DDR
holds the current image for other readers, such as the display controller.

The ARM loader writes the kernel and the device tree through the window
while the cores are held in reset, then the address of the tree and the
entry point, which the boot ROM loads into `%r7` and jumps to. The register
block is listed at the top of `rtl/kv260_c33_linux.sv`;
`host/c33linux.c` is the loader shared by the testbench and the daemon. It
sets the guest RAM size, framebuffer location and CPU frequency in the
tree. The software emulator shares the tree patcher and sets the memory
layout when given `-m`.

### Simulation

`make -C kv260 linux-test` builds `kv260/build/linux-test`, the fabric in
Verilator with the ARM side played over the AXI ports and the PS DDR
modelled behind the HP port. It takes the command line of `wremu-kv260`,
including `-m MIB` for the guest RAM.

```sh
make -C kv260 linux-test
kv260/build/linux-test --test-window
kv260/tools/mmu-test.py --disk root.img --emulator kv260/build/linux-test \
	--ram 256 --timeout 10800
```

| Target | What it checks |
| --- | --- |
| `test-smp` | the arbitration of the cluster, then a bare-metal program on four CPUs: atomics, reservations, timers and interprocessor interrupts |
| `test-smp-stress` | longer random runs of the caches and the window against a memory model |
| `test-l2` | the AXI write queue, back-to-back masked writes, and reads against a memory model |
| `test-window` | every AXI burst shape on both ports, stalls, evictions, the write-through range, and the block map at 3 GiB |
| `test-ram` | the internal RAM from a C33 program |
| `test-console`, `test-rng` | the console queues and the entropy device |

`linux-test` scatters blocks across both DDR banks above 2 GiB. Use `-M` to
exercise the same path at smaller sizes.

For longer runs, `make -C kv260 linux-test-pgo` builds a faster
`kv260/build/linux-test-pgo` alongside the regular simulator. Pass that
path to `--emulator`. It needs Clang and a matching `llvm-profdata`
(`xcrun llvm-profdata` on macOS). Override `PGO_CXX` and `LLVM_PROFDATA`
to select another installation. The build profiles the window test and the
start of a diskless 256 MiB boot, then recompiles with the merged profile.
Set `LINUX_KERNEL` and `LINUX_DTB` to train on another kernel.

For repeated benchmarks on disposable images, `tools/guest-run.py`,
`tools/mmu-test.py` and `tools/x11-test.py` accept `--fast-poweroff`. After
the tests they run `poweroff -f` in the guest, which skips the shutdown
hooks and delays of init. The runners still check for guest poweroff and
AXI errors on the fabric.

### Profiling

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

`make -C kv260 fpga-linux` runs Vivado in the VM (`vm/run.sh`). The output
directory is `/tmp/kv260-vivado/c33-linux` (`FPGA_OUT`). It holds
`kv260-c33-linux.bit.bin`, the checkpoints and the clock, timing, routing
and utilization reports. `hierarchy.rpt` breaks utilization down by module.
`timing.rpt` covers the whole machine. `vector-timing.rpt` shows the 50
worst setup paths ending in the vector units, including paths from the
data caches and scalar pipelines.

The clock wizard takes the buffered 100 MHz clock of the PS. The build
checks that `clk_pl_0` is the master of the fabric clock and keeps 100 ps of
input jitter on it. The post-route pass adds setup uncertainty for physical
optimization, then restores nominal timing before checking setup and hold.
The default is 0.20 ns, and `POST_ROUTE_GUARD_NS=0` skips the pass. Keep a
separate `FPGA_OUT` for each experiment. [SMP.md](SMP.md#fpga-build) has the
clock ratios and the utilization.

### The ARM window

The ARM daemon uses aligned 128-bit loads and stores for the guest RAM
window. AArch64 LDR and STR on a Q register use the full HPM0 width. At the
edges the daemon uses aligned 8, 4, 2 or 1 byte transfers. A 16-bit ring
index takes one transfer.

The 128-bit AXI4 path runs through the interconnect to both targets. Each
RAM beat addresses one 16-byte line, and partial writes select byte lanes
in that line. The control block serializes the addressed 32-bit registers
within each beat. Each read side effect happens once even if the ARM
stalls. The write response waits for the final store to finish.

To measure the window on the board, stop the guest and leave the design
loaded. Keep the guest stopped until the test exits: `window-bench`
snapshots the first 1.5 MiB of guest RAM, writes back those bytes, reads
them and checks the data and the AXI error count.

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
selects CPU copies. Short reads and writes into the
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
to 3,072. It defaults to 256. The daemon `c33-linuxd`
loads the kernel, serves the devices and makes the terminal the console of the
guest.

```sh
cd arm && make && sudo make install BITSTREAM=../kv260-c33-linux.bit.bin
sudo xmutil unloadapp
sudo xmutil loadapp kv260-c33-linux
sudo c33-linuxd -k vmlinux -d kv260.dtb -b root.img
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
replaces the wiring of the starter kit. [fan.tcl](fpga/fan.tcl)
selects bit 2 of the PS TTC0 waveform bus and sends it directly to
[HDA20 on pin A12](fpga/fan.xdc). The build routes just this net after optimizing the
CPUs so the extra pin doesn't change the placement.
Ubuntu's device tree selects the 40 µs period (25 kHz) and polarity.
Fan control works independently of the guest while the design is loaded.

#### Giving the C33 Linux desktop 3 GiB

The kernel uses RAM above the linear map as high memory. The loader moves the
device tree and framebuffer to the new top of RAM. The same root disk
works at every size. The ARM boot partition and `cma=800M` stay as
shipped.

With `kv260-machine` managing the C33, set a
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
from coherent memory, trying smaller sizes down to 8 MiB if needed.
Only this tail supports dma-buf export. Direct scanout needs at least
4 MiB in this tail at 1024×768 or 8 MiB at 1920×1080. Up to 512 MiB the
driver uses one contiguous allocation.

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
sudo c33-linuxd -t c33tap0 -k vmlinux -d kv260.dtb -b linux.img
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
column, then writes the 32-bit and one-bit images in scanline order.
The other layouts keep Xlib's pixel accessors. A second test compared
15,257 output pixels per depth, checked the original pixmap after
each resize and checked conversion from a mask to screen depth.

In a 190 MHz RTL run, timing the copy together with the same 12
resizes and syncs reduced the X request count from 156 to 84 at
each depth. The depth-one masks took 20.81 ms before the change
and 11.70 ms afterward. The RGB565 icons took 23.84 and 13.24 ms.
The 24-bit and 32-bit tests each went from about 27 to 19 ms.

Run `DISPLAY=:0 ./window-check --background` to hash all 786,432
pixels of the published root pixmap. Windows can cover it.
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
Mac, over ssh:

```sh
ssh -t -C -Y ubuntu@kv260 'cd c33-linux && sudo --preserve-env=DISPLAY \
	XAUTHORITY=$HOME/.Xauthority SDL_RENDER_DRIVER=software \
	SDL_FRAMEBUFFER_ACCELERATION=0 LD_PRELOAD=/usr/local/lib/wikireader-noshm.so \
	c33-linuxd -w -k vmlinux -d kv260.dtb -b root.img'
```

`-o` shows the framebuffer on the display output of the board instead: the
HDMI and DisplayPort connectors, both driven by the PS DisplayPort
controller through the splitter on the carrier card. The daemon sets the
write-through range to the framebuffer, exports that part of guest RAM
from the driver as a dma-buf (`WIKIREADER_IOC_DMABUF`,
`arm/driver/wikireader-kv260.h`), imports it into `/dev/dri/card0` and
sets 1024x768 on the first connected output, with the 32-bit format of the
guest framebuffer on the graphics layer. Xorg draws in software on
the C33, normally [straight into the framebuffer](#direct-scanout).
With an ordinary DRM buffer, the guest's simpledrm driver copies damaged
regions on `drmModeDirtyFB`. The controller scans the framebuffer at the
refresh rate. The ARM doesn't copy frames.

Use `-H` in place of `-o` for 1920×1080, or set `C33_DISPLAY=1080p`
in `/etc/default/kv260-machine` for the next desktop start. Remove the
setting to return to 1024×768. If the carrier doesn't report a 1080p
mode, `-H` requests standard 1080p60 timings. The board and Xorg both
ran at 1920×1080 with direct scanout.
The loader reserves the top 8 MiB for the framebuffer and puts the
device tree 10 MiB below the top of RAM. The MMU kernel maps the last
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
sudo c33-linuxd -o -k vmlinux -d kv260.dtb -b root.img
```

### Start at power-on

`arm/kv260-machine` starts the machine at power-on, from a systemd unit.
Install the design first, set the paths of the images in
`/etc/default/kv260-machine`, and start it:

```sh
cd arm && sudo make install-machine
sudo kv260-machine start        # now and at power-on
sudo kv260-machine console      # the serial console; Ctrl-b d leaves it
sudo kv260-machine stop         # until the next power-on
```

It loads the design, starts the network connection `c33`, and uses the
display output when a display is connected at that time; a display connected
later is used after the machine is started again. After some warm reboots the
USB hub of the carrier card is absent, and the script then binds the USB
host controller again. A stop or a reboot of the board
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
