# C33 Linux hand-off

`README.md` describes what the port does and how to build it. This file is for
whoever picks the work up next: what has been proven and where, what is left,
and the things that cost a day to learn.

**NEVER BYPASS GRIFO.** Every emulator run, whether a test, a timing or a quick
check, boots MBR -> Grifo -> init.app -> linux.app, as `boot-test.sh` and
`app-test.py` do. A direct boot runs at 48 MHz without Grifo and is never
right.

## State

The port runs Linux 7.4 (`revisions`, from the mainline tree). It boots
the production path and the Grifo launcher path, mounts the card, runs BusyBox
as PID 1, draws a userspace terminal on the panel, takes touch input, blanks
the display when idle, suspends to idle, and wakes on a touch. Battery and
board temperature come through IIO, `generic-adc-battery` and
`ntc_thermistor`; the watchdog through the watchdog core; the pins through a
pinctrl driver (`drivers/pinctrl/pinctrl-s1c33.c`, which also owns the GPIOs);
the SD card's HSDMA through DMAengine (`drivers/dma/s1c33-hsdma.c`).
`boot-test.sh` and `app-test.py` both pass, both through Grifo. It also runs
X11 (Xorg 26.1, twm, xeyes and xterm): see "X11: where it stands".

On Linux 7.4 all 47 kernel patches apply in order, and `boot-test.sh` and
`net-test.py` pass in wremu (2026-12-28).

Validated 2026-12-13 in wremu on Linux 7.4-rc6: full-chain `boot-test.sh`,
`app-test.py` (including launcher reboot and suspend with live-thread TLS),
`debug/core-test.py`, `x11/run.py`, `cc-test.py` (tcc and pcc), the Go
smoke test and 24 of the 25 local LTP port regressions pass with a root
image built from Buildroot 2026.11. All 40 kernel patches apply in order to
pristine v7.4-rc6. In rc6, msync() returns -ENOMEM for a length that
wraps when rounded up, so 0026's own check for it is removed.
`c33_nommu_warnings` fails: its expected MAX_PAGE_ORDER is hard-coded as
10, and its 8 MiB anonymous mmap() (order 11) succeeds since
ARCH_FORCE_MAX_ORDER was raised to 12 for the Go port (8b15050e). One
`app-test.py` run on rc5 with an older root image ended in `terminate called
after throwing an instance of 'Thrown'` from the C++ test; five later runs
(rc4 and rc5, old and new image) passed, and the cause is not known. The root image and the musl sysroot
are built against Linux 7.4's UAPI headers, `BR2_TOOLCHAIN_EXTERNAL_HEADERS_7_4`
(an option of Buildroot master), and strace is 7.4 (patch 0011). Validated 2026-12-02 in wremu on those
headers: `boot-test.sh`, `app-test.py` and `cc-test.py` pass for both the
GCC world and the LLVM one (`llvm-world.sh`, README "Building with LLVM"),
with the LLVM C++ test absent in that build. The GCC C++ test's
`terminate called after throwing an instance of 'Thrown'` came
back once on the GCC world that day and passed on the rerun. Measured with `compare-images.py` against the 2026.08.1
image, boot to the prompt (4.24 against 4.21 s), exec time (59 ms), startx
(25.5 s) and memory at the prompt (22,848 KB) are the same, and 20 KB less
is available with X up.

The LLVM toolchain now installs libc++, libc++abi and libunwind in its
sysroot. The C33 unwinder finds each module's frame tables and data
pointer through musl's FDPIC load map. Buildroot copies the shared
runtimes into the root image. On 2026-12-02 the rebuilt LLVM image passed
`boot-test.sh`, `app-test.py`, `cc-test.py` and `x11/run.py` through
Grifo in wremu. Static and dynamic C++20 smoke programs also passed.

The series keeps upstream's deferred NOMMU region registration and error
cleanup, and drops our duplicate mapping-count check. C33 uses the generic
syscall-entry API and exposes its existing register set to ptrace;
the syscall-entry regression checks number rewriting and preservation
of a tracer-supplied return value. Logs are `artifacts/kernel-7.4-rc6-*` and
`artifacts/buildroot-2026.11-*`.
Linux 7.3 and 7.4 have not yet been checked on physical hardware; the device
results below describe earlier kernels.

Device round trips now go through one script: `card/bin/check` is copied to
`bin/check` on the card, the user types `check` at the prompt, and it writes
`check.txt` (build, boot arguments, battery, the boot's card traffic, an
md5 of `linux.app` read uncached, a raw 4 MB card read untimed and again
timed by phase, Grifo's `bootlog.txt`, the kernel's warnings and the whole
timed kernel log). Keep it short; it was trimmed once already.

The card's `init.ini` line in use is:

```text
linux.ico : linux.app wr.blank=300 wr.suspend=600 wr.pmlog printk.time=1 s1c33_sd.timing=1
```

`printk.time=1` makes `check`'s kernel log a boot timeline (`wr-console`
ends it with "prompt up N s"), and `s1c33_sd.timing=1` counts card traffic
from boot. The card also holds `bootlog.on` (Grifo appends every
application load, with its phases, to `bootlog.txt`) and `zimlog.on` (ZIM
appends its startup to `zimboot.log`). All four are measurement switches:
take them off once the measuring is done, since each writes to the card or
the log.

The console counts only input and screen output as activity, and `check`
writes to its file, so shorter timeouts blank the panel (which stops the LCD
controller's IVRAM reads and changes the bus under a timed read) or suspend
the machine mid-run.

Boot arguments reach the kernel from that line. Other knobs: `wr.pmlog` appends
`/proc/interrupts` either side of each suspend to `linuxpm.txt` on the card,
`s1c33_wake=<seconds>` sets the suspend wake poll (`0` disables it),
`no_console_suspend` keeps printk alive through the suspend path, and
`earlycon=s1c33,mmio,0x300b00` reports before platform drivers probe if a
serial adapter is attached. The console only prints warnings unless the line
carries `loglevel=7`, which has to come before `earlycon=` for the early
messages to show.

## What is proven on hardware, and what is not

A stock unit has no serial, so device results come back as files early
userspace writes to the card: `linuxhw.txt` (memory, clocksource, regulators,
input devices, contrast, `wr-selftest`'s results, interrupt counts, date) and
`linuxpm.txt` under `wr.pmlog`. `linuxhw.txt`, `linux.ok` and the userspace
checks behind them only run with `wr.selftest` on the card's `init.ini` line,
for example `linux.ico : linux.app wr.selftest`; a plain launcher boot skips
them to reach the console sooner. The report starts twenty quiet seconds after
the card mounts and takes another six, so give a boot half a minute before
pulling the card; the delay keeps its execs and sync writes off whatever is
being typed, which is also what makes the boot test's latency bound stable. The first silicon report is
checked in as `linux-device.txt`.

Validated on the user's board:

- SDRAM size probed from the controller; 32 MiB on that unit.
- `s1c33-t16` is the live clocksource, so timer 0's output really does clock
  timer 5 on the board, and the tick stops when idle.
- MCLK is 60 MHz under Grifo, against the 48 MHz reset clock.
- Display blanking, suspend-to-idle, and tap-to-wake.
- A touch wakes this core out of HALT by itself. Measured with the poll
  disabled (`s1c33_wake=0`): the timer-3 count stayed at zero across the sleep
  while the UART1 receive count climbed. The poll is slow insurance for causes
  this core ignores, such as an HSDMA completion, not the wake path.

Validated 2026-09-24 in a second round trip (`linux-device.txt` is that
report): the clock gates, `spi_register_board_info()`, the SD regulators and
`GENERIC_ENTRY`. On the board `sd-vcc` and `sd-buffer` both report enabled with
one user each, the card enumerates as `spi0.0`, the three freestanding tests
pass, and blank, suspend and tap-to-wake still work. The card was a 119 GiB
SDXC.

Two emulator gaps to keep in mind, since they are the reason that round trip
was needed:

- `wremu` honours the CMU gate bits for the timers, the watchdog, HSDMA and,
  since this round trip, the SPI block and both serial ports
  (`emulator/src/cmu.c`). An unclocked block drops writes, reads as zero and
  raises nothing; the run summary's `cmu gates` line counts the traffic. So a
  wrong gate mask now fails the boot test instead of waiting for silicon.
- The emulator models the SD rail (P32, active low) and the card refuses to
  work unpowered, which is why the regulator conversion failed loudly here
  before it could fail on the card. Since this round trip it also models the
  level-buffer enable (P33): with the buffer off the card sees no clock and
  no chip select and MISO idles high, and the `sd:` summary line counts the
  exchanges made in that state. A driver that talks before `vqmmc` is up now
  fails here.

Validated 2026-09-27 on the user's board: kernel 7.2.8; battery (2.66 V,
the same reading Grifo's own formula gives) and temperature (about 24 C);
the watchdog, with its daemon running; the pin registers matching what the
old board code set, and the buttons and power switch interrupting; SD reads
through DMAengine, byte for byte, at every step of the read work below.
Grifo leaves P63 as #WDT_NMI, which is harmless with NMI off.

Validated 2026-10-01 on the user's board (`check.txt`, `thread.txt`):
`ld.so`'s call-free relocation loop and stack symbol cache, the compiler's
forwarding descriptor at variadic and unprototyped calls only, short calls
in userland, the executables' call-free self-relocation, and `s1c33-sd`'s
32 scatterlist segments. `linux.app`'s md5 matches; every thread, atomic,
IPC and C++ test passes; `/bin/true` spawn/exec/wait is 92 ms (133 ms with
the system of the morning of 2026-09-30, a 1.5x gap to wremu's 60 ms) and
mutex lock/unlock 12.7 us; a raw 4 MB read is 2.92 s; Grifo loads
`linux.app` in 2.90 s; the prompt is up 5.20 s after the kernel starts.
X by touch has not been rerun on this build.

## SD card reads: where they stand

A raw 4 MB read (`dd` from `/dev/mmcblk0`, page cache dropped) takes 2.87
to 2.89 s on the device (1.46 MB/s, 78% of the wire). The wire limit at
MCLK/4 is 1.875 MB/s, 2.2 s; the SPI block cannot divide MCLK by less than
4. Multiple-block reads are streamed (`sd_read_stream()`): the CPU finds the
first token, then the read comes in by DMA into a 64 KB ring while the CPU
finds each token and unpacks and checks each block behind it, by the
transfer's residue. Transfers restart as soon as they end and there is
room (`sd_stream_kick()` after each block, an hrtimer between requests).
The stream outlives the request: the stop command is answered without being
sent, and a request that reads on finds its blocks in hand (42 KB on
average). Anything else closes it (`sd_stream_close()`). While a transfer
runs the idle loop polls (`cpu_idle_poll_ctrl()`): HALT drops SPI DMA
requests for good. Per 512-byte block on the device (`read_timing`,
cycles):

| Phase | Cycles | What it is |
|---|---|---|
| token | 1,210 | first tokens (CPU, 4 of 37 requests) and the gaps |
| setup | 940 | looking at and restarting the ring's transfers |
| check | 9,760 | `sd_unpack_crc()`, ring to the request, from A0 RAM |
| poll | 1,090 | waiting for blocks to come in |
| outside the driver | ~8,000 | copy to user, page cache, the tick |

This card's gaps are 2 bytes, so a block is 517 bytes of stream, about
141 cycles a word against the wire's 128: 18,200 a block. A read takes
about 21,100.

Read a block at a time (single blocks, and cards that shift their tokens,
which also stop streaming for good), a block's transfer takes about 19,600
cycles against 16,400 on the wire whatever the CPU does beside it. Measured
on the device and ruled out as the cause: writing to IVRAM bounce buffers
instead of SDRAM (20,700), eight loads then eight stores in the check
(20,400 against 20,300 to 20,500), the check from its SDRAM copy (19,300
for the check alone; A0 RAM code does not crowd the DMA), and the check
after the transfer instead of beside it (19,600). Since a stream's words
cost 13 over the wire, most of the extra is each transfer getting going.

The user keeps DMAengine and the block CRC; both were asked and settled.

What was built on the way, in `README.md` in detail: the streamed read,
kept open across sequential requests, with residue and a fixed-address
(interleaved) transmit descriptor in the DMA provider; the pipelined block-at-a-time read (start N+1, check N,
prepare N+2, wait); `sd_unpack_crc()`, slice-by-4 on
wire-order words plus the byte swap in one pass; A0 RAM code
(`asm/iram.h`, `kernel/iram.c`), where it, `memcpy`/`memset`/`memmove`
(`lib/string.S`, eight loads then eight stores) and division (`lib/div.S`)
run; the all-ones transmit buffer in DST RAM; `/sys/module/iram_bench/
parameters/run`, which times the same loops from SDRAM and from A0 RAM;
and `read_timing`. Emulator and device results of both tools are in
`artifacts/perf/` (gitignored).

wremu matches (`emulator/README.md`, `dma_async`): SPI DMA runs beside the
CPU and shares the bus with it, the DMA outranking the CPU, fitted to
`emulator/tools/spi_dma_bench` on the device. On the kernel the device last
ran `check` with, a timed raw 4 MB read takes 2.92 s in wremu as on the
device, at 13,400 driver cycles a block against the device's 13,700 less
its writes: token 1,110 against 1,200, setup 820 against 810, check 8,460
against 9,450, and the wait for data 2,780 against 1,890. The check is
short by what wremu undercharges a CPU copy between two banks (libc 10.5%
in the memory-copy benchmark). Its per-word DMA
cost is a fitted constant (`dma_extra`), so it cannot judge changes to what
the DMA does per word; those need the device.

## Boot: where it stands

On the device (launcher `init.ini` line with `printk.time=1
s1c33_sd.timing=1` and `bootlog.on` on the card, then `check`): Grifo loads
`linux.app` in 2.5 s (113 reads, 1.8 s of them reading), and the prompt is
up 4.12 s after the kernel starts. From the tap: the icon stays inverted
about 2.5 s, the boot screen about 4 s. Before this round it was 10 s and 7.4 s.

| Kernel uptime | Device | wremu (`SPC=1`, penalty 0) |
|---|---|---|
| SD host registered | 0.94 s | 0.94 s |
| `/init` (`rootstart`) | 1.18 s | 1.27 s |
| ext4 mounted | 2.13 s | 1.73 s |
| prompt | 4.12 s | 3.57 s |

Local sockets and VTs (for X) came after these measurements: about 0.6 s
more to the prompt in wremu, not yet timed on the device. FDPIC shared
libraries came after that. On the device the prompt is up 4.76 s after the
kernel starts, against 4.12 for the static bFLT system before the X sockets
and VTs. It took 7.58 at first: every read into `linux.img` walks its FAT
chain, 32,768 clusters at the boot volume's 512-byte cluster size, and the
card had it in 57 pieces all over the FAT. `patches/perf/0020` follows runs of
consecutive clusters with a load and a compare and reads the FAT ahead of a
walk; `/tmp` and `/run` became tmpfs (X's files there were replayed from
the journal, 1.6 s); and the partition was re-laid out with `linux.img`
first and in one piece (6.05 -> 4.76 s). `card-boot.py` boots wremu on a
`dd` copy of the card's partition and matched the device within 0.1 s both
before and after; a fixture card (`SPC=1 WR_FAT_FRAGMENT=128` with
`artifacts/perf/x11/timeline_app.py`) does not, since its fragments run
forwards. The first exec reads libc's whole 489 KB of text
(the boot reads 1,249 KB from the image against 717 KB), and `ld.so` is
about 0.2 s of the boot's CPU. Linking the libraries `-Bsymbolic`, as
FRV's uClibc does, saved 0.12 s; they bind as ELF has them instead.

What this round found and did, device-only mostly:
- The device's 64 MB FAT32 boot volume has 512-byte clusters, so Grifo read
  every application one sector a command. FatFs `f_read` merges clusters
  that follow on the card; Grifo streams multiple-block reads
  (`grifo/src/sd_dma.c`). A transfer that ended 4 bytes short of the ring's
  end failed the stream on the device and left the rest to byte PIO (10 s);
  a one-word transfer now goes without the transmit DMA, in Grifo and in
  the Linux host, and a failed stream falls back to block-at-a-time DMA.
- The SD host's power-up waited for busy to end on a line that reads zeros
  until the card is in SPI mode: 3 s every boot. It now resets the card
  until it answers idle (at once, on this card).
- The root image's journal was replayed every boot (1.5 s): `late` freezes
  and thaws the root after the seed save.
- Linux side before that: no ext4 orphan file (0.34 s), `rootstart` mounts
  the kernel file systems, the self-tests in their own file, `seedrng` and
  the watchdog daemon from `inittab`, no KALLSYMS.

The device's boot traffic (read, then waiting for `late`): 1,871 blocks in
448 requests, 586 commands, 356 blocks written; writes are the dearest
phase (about 20,000 cycles a block read, overall). With the device's
512-byte clusters and a fragmented image (`SPC=1 WR_FAT_FRAGMENT=128`),
wremu's card time for the FDPIC boot matches the device's: 121.8M cycles
against 124.3M, for 3,406 blocks in 324 requests against 3,483 in 373. By
phase, the device waits about twice as long for a data token (35,000
cycles a request against 17,500) and writes a quarter faster; the model's
`sd_read_latency` and `sd_write_latency` are fitted to Grifo and ZIM too,
so they stay.

## Power states

No current has ever been measured in any of these; `zim/BATTERY.md` says so.

Grifo: running; ZIM's 20 ms HALT waits (clocks and SDRAM on, card on); deep
suspend whenever an application waits for input with nothing to do (CPU
clock to OSC3/32, SDRAM in self-refresh, peripheral clocks gated, `slp`;
the LCD controller keeps the image; the card's supply off with
`CARD_POWER=OFF`); and power off after 120 s in deep suspend, the rail cut.

Linux: idle HALT at full clock with SDRAM active (the tick stops when idle);
`wr.blank` powers down only the panel and its controller; `wr.suspend` (and
the power switch) is suspend-to-idle, processes frozen and the tick stopped,
still full clock and SDRAM active. There is no deeper state: no
`suspend_ops`, since parking SDRAM in self-refresh needs code in internal
RAM, as Grifo's `SuspendCode` does, and Linux cannot cut power. Grifo's
everyday idle is deeper than Linux's deepest state; that is likely the
largest battery gap in the system, more than any card policy.

`initcall_debug` durations in exact multiples of 10 ms are the CPU being
shared with other work until the next tick (PREEMPT_NONE), not idling: a
kthread's creation measured 5 to 85 ms busy with no idle entry. Boot is
CPU-bound; the idle column hardly moves before the console.

Left, largest first:
- **Restarting the card on every application start**: Grifo's phase log
  (`bootlog.txt`) puts 442 ms of `linux.app`'s 2.5 s in `File_open`, where
  wremu takes none. Grifo is built `CARD_POWER=OFF`, so a deep suspend (the
  launcher waiting for a tap) removes the card's supply and the next file
  operation initialises it again; this 128 GB card takes about 440 ms,
  `zim/BATTERY.md`'s 174. `CARD_POWER=KEEP` (a build switch in Grifo's
  Makefile) would keep it, at the card's standby current for at most the
  120 s before Grifo powers off; keeping it only while the launcher waits
  would need a syscall. The user is deciding; nothing measures current.
- **Initcalls**, about 0.9 s on the device: sysfs nodes, slab, message
  formatting, and power-up delays.
- **The boot's writes**: 356 blocks, the dearest card phase.
- **Grifo's reading**, 1.8 s for 2.9 MB. An LZ4 kernel was estimated and
  dropped: at 1.7 MB/s it saves about 0.1 s (decompression from A0 RAM at 8
  to 10 cycles a byte, against 35 a byte loaded).
- **`wr-console`'s start**, about 0.4 s to its first prompt, much of it the
  execs of the four processes init starts at once.

## X11: where it stands

The default `startx` session now puts a 32x22 xterm login shell on the left
and 64x48 xeyes on the right. A public-domain X.Org 5x8 Latin-1 bitmap is
compiled into libXfont2 beside fixed and cursor (4,221 compressed bytes).
The launcher enters `uname -a; cat /proc/cpuinfo` through the PTY
once the shell's line editor is ready, leaving the real echoed command,
output and next prompt visible. Ctrl-L clears the banner first; the command
is retained in shell history. The root menu's Xterm entry opens another shell.
Xterm 414 is an ordinary FDPIC
X client. The `wr-xterm` launcher supplies its PTY through the supported
`-S` option, using `posix_spawn` and a separate controlling-terminal helper
instead of xterm's unavailable `fork` path. The upstream binary lives at
`/usr/libexec/xterm`; `/usr/bin/xterm` is the launcher.

Validated 2026-10-22 in wremu with Linux 7.3: `make -C linux x11-test`
checks the PTY, foreground session, terminal size, TERM/WINDOWID, command
execution followed by the same shell waiting for input, visible side-by-side
X windows, session cleanup and the default desktop.
The normal boot and application tests pass with the new 16 MiB root image.
The CPU-info and smaller-font update's saved run and screenshot are in
`artifacts/x11-cpuinfo-run/`; xterm has not yet been checked
on hardware. The rebuilt `linux.img` was installed on WRBOOT, verified after
unmount/remount, and the card ejected. The prior image is in
`artifacts/sd-before-cpuinfo.lndi7kjq/`; hashes are in
`artifacts/sd-cpuinfo-install.txt`.

`startx` at the console prompt brings up X on the classic grey weave with
twm, xeyes, an xterm and the on-screen keyboard; dragging on the background
moves the pointer and the eyes follow, holding still for 0.6 s opens twm's
menu, and its Exit gives the panel back to the console. `startx CLIENT --
SERVER-ARGS` works as usual. The server is Xorg 26.1.0, proven in wremu
through Grifo (`make -C linux x11-test`); the device ran this session under
xorg-server 1.19's kdrive `Xfbdev` (2026-09-28), which Xorg replaced.
Buildroot patches 0013 to 0036 move the server, the X libraries,
xorgproto, xkeyboard-config, the fonts, xterm, libinput, libevdev and
FreeType to the newest releases.
`README.md` has the design; this is what exists and what it measured.

The pieces:
- Kernel: `CONFIG_NET` with only `AF_UNIX`; VTs behind the dummy console,
  registered on allocation (`patches/perf/0018`); `FB_PROVIDE_GET_FB_UNMAPPED_AREA`
  for a no-MMU `mmap` of the panel; `INIT_STACK_NONE`; `__iramfunc` is
  `flatten`; the SD stream wait yields (`cond_resched()`).
- `initramfs/rootstart.c` makes `/dev/tty1..12`; `console/wr-console.c` holds
  VT 1 in `VT_PROCESS` mode and repaints on acquire.
- Buildroot: FDPIC with shared libraries and `buildroot/patches/0003`
  (libXfont2 built-in fonts only);
  the defconfig adds X and `-ffunction-sections -fdata-sections`/
  `--gc-sections` for everything.
- `buildroot/external/package/wr-xorg`: Buildroot's `xorg-server` with its
  `modesetting` driver on DRM and `libinput`, configured (the extensions nothing uses off,
  a 128 KB stack, a keymap compiled at build time), with `startx`, which
  writes `/tmp/xorg.conf` since there is no udev, `wikireader.twmrc`,
  `xkeyboard` and the keymap. `buildroot/patches/0006` lets Buildroot build
  the server without an MMU and its input drivers with libudev-zero.
  `patches/xserver_xorg-server`: vfork, the precompiled keymap, clip-band
  bisection in `fbFillSpans`, event lists of ten, no motion history,
  an event queue that starts at 16 entries,
  modprobe through vfork, a meson switch for Composite, and
  modesetting at one bit a pixel: a `D1` dumb buffer, which the LCD
  controller scans in place, filled from the shadow through a table that
  reverses each byte and inverts it, bitmaps in the bit order of fb. Present and
  pciaccess stay in the server, DRI2 and Composite are off (the 32-bit
  visual of Composite puts each window on it in a 32-bit off-screen
  pixmap), and meson always builds Record and DBE. X talks
  to DRM directly, as the console does; the kernel has no fbdev.
- `buildroot/external/patches`: twm opens the root menu only after a still
  hold; xeyes asks for XInput 2.2, drops stale raw motion and moves its
  pupils without trigonometry; libX11 drops the East Asian charsets.
- The Linux toolchain's libgcc is soft-fp (`host-tools/toolchain-c33/gcc`,
  `c33/sfp-machine.h`); 2,000 IEEE vectors matched bit for bit
  (`artifacts/fptest`, gitignored).

Measured in wremu under the earlier `Xfbdev`, before adding xterm, launcher
path:

| | |
|---|---|
| A drag frame (under twm) | 45 ms of CPU: X server 42%, kernel 38%, xeyes 15% |
| A frame's kernel work | about 57 syscalls (xeyes 37, mostly reads that find nothing), 14 context switches, 10 ticks; the scheduler's load tracking is a third of the kernel's share |
| `startx` to the first pupils | 6.3 s, most of it reading 3.3 MB of programs from the card; a second `startx` in the same boot loads the server in 0.6 s instead of 1.8 |
| RAM | 15.6 MB available with X up; static bFLT X had 14.9 free (17.0 available). 3.97 MB of text mapped, the libraries whole |
| Boot cost of sockets and VTs | about 0.6 s to the prompt |

RAM with the default desktop (twm, xeyes, xterm and its shell, the
keyboard), measured in wremu through Grifo: 13.5 MB available, 7.3 MB
free. The programs hold 10.5 MB, 6.1 MB of it text, which is loaded
whole without an MMU; the page cache holds 8.3 MB, which the kernel
reclaims on demand, and slab 2.0 MB. Of the 10.5 MB, 3.9 MB is the
server, 1.4 MB xterm and its launcher, and 0.6 MB each twm and the
keyboard. glxgears from the twm menu takes 4.7 MB more (2.9 MB the text
of libGL; 1.4 MB of the 1.8 MB of writable memory is still zero), so it
is not part of the default desktop. xterm is built without calls into
ncurses (`patches/xterm/0003`, 300 KB), and mallocng maps each metadata
area alone (`musl/patches/perf/0037`, 200 KB down to 88 KB over the
desktop). At the prompt, 23.0 MB is available. Against `Xfbdev`, measured the
same way, Xorg on `/dev/fb0` cost 1.2 MB, brought the desktop up 5.5 s later
and took 12% more server CPU a touch; drawing the same one-bit shadow, it
drew at the same cost. modesetting against that fbdev route, on one image:
the same CPU a touch (228 ms of server, 830 against 838 in all), 70 KB more
(libdrm) and 26.6 s against 26.0 to the keyboard. Upstream
sizes several buffers on the assumption that untouched zero pages cost
nothing, which without an MMU they do not, so the port cuts them: twm's
binding table holds three buttons (`patches/xapp_twm/0002`, 410 KB), the
server's event lists hold ten events (`patches/xserver_xorg-server/0004`,
460 KB), the motion history is off (`0005`, 110 KB) and the event queue
starts at 16 entries and doubles when full (`0014`, 1.3 MB); the server is built
without XRes, Xv, ScreenSaver, DPMS, DGA, XACE or DRI2. To
find more: `ask-app.py` with `-- -D
0x10000000 -L 0x2000000 -O ram.bin` saves all of RAM after the commands,
and `/proc/PID/maps` addresses index it directly (no MMU); all-zero pages
in a live block are the sign.

Measured and rejected, so nobody repeats them: a `-Os` kernel (488 KB
smaller, 40% slower in the kernel), low-resolution timers (no gain), full
preemption (`ARCH_NO_PREEMPT` dropped: 215 KB more kernel, 0.9 s slower boot,
slower frames and a slower `startx`), `-extension RENDER` (the server starts
sooner but the clients are the critical path), starting twm before xeyes
(no difference), and data segments that start on a page boundary
(`DATA_ADDR` in `c33fdpic.sh`: the data mappings of the desktop shrink by
148 KB, but `reclaim_gaps()` in musl donates the bytes before each data
segment to malloc, and without them the heaps grow by 92 KB; 52 KB more
available, for 312 KB more of the image in padding and a failing
`ld-elf/pr19162`).

The measuring tools are in `artifacts/perf/x11/` (gitignored), all through
Grifo: `xbench.sh LABEL` (eight scripted drags, frames and CPU per frame by
program), `xstart.sh LABEL` (the `startx` timeline from server-side probes),
`kcount.sh`/`ucount.sh` (kernel events and per-program syscalls per frame),
`uprof.py` (a `-F` profile attributed to the kernel and each X program),
`kvariant.sh NAME OPTIONS` (a kernel config variant in its own build
directory) and a copy of `timeline_app.py`. `APP=`, `IMG=`, `VMLINUX=`,
`XQ=` and `XEYES_BASE`/`TWM_BASE` choose what they run and how they read
it; the programs' load addresses move when their sizes do, so read them
from `/proc/PID/maps` after a size change. `ARGS='-- -nocursor'` measures
without the cursor (about a fifth of a frame).

## Wayland: where it stands

Out of the image since 2026-11-01: it worked, and cost more than X for no
gain (the user's call). Its packages and patches stay in the tree, off;
`README.md` says how to turn it on. What it left that the X image keeps:
the uClibc-ng allocator finger and `memalign` fix with `malloc-test`, the
strict-C `struct stat` fix, C11 threads, `timespec_get`, `reallocarray`,
`CONFIG_MEMFD_CREATE`, `console/wr-keys.h`.

`startw` runs cage (wlroots, pixman, DRM) with foot in it and `wlkeyboard`
along the bottom; taps on the keyboard type into foot's shell. Validated in
wremu through Grifo 2026-11-01 by `make -C linux wayland-test`; never run
on the device.

What it took, beyond packages: a C33 libffi (`make -C linux libffi-test`,
179 of 180), uClibc-ng's C11 threads, strict-C11 `timespec`, `reallocarray`
for the no-MMU allocator, locales (foot runs no shell without UTF-8) and the
strict-C `struct stat` fix (FreeType smashed its stack); `CONFIG_MEMFD_CREATE`
on ramfs; libxkbcommon mapping files privately; vfork in cage and foot; the
layer shell in cage; a build-time US keymap; 64 KB stacks for cage and foot.

Measured in wremu, foot's first frame after `startw`: 18 s on a fresh image,
14 s on a later start (fontconfig's cache). Profiles came from
`linux/profile-report.py` over a quiet window with `/proc/PID/maps`; a
window's PC buckets mix programs that used the same addresses in turn
without an MMU, so check them against `/proc/PID/stat` times. What it
took, from more than 50 s: uClibc-ng's free-list finger (`0039`), a 29 KB
keymap, cage compiling one keymap and wlroots writing it out once and
recognising it back from `wlkeyboard`, which forwards the compositor's
keymap; a PCF font; fontconfig without its default configuration or its
templates; libinput without vendor and machine quirks. On the way,
`malloc-test` found `memalign` corrupting the heap in stock uClibc-ng
(`0040`).

Left, measured: reading 3 MB of programs and the font from the card; one
keymap compile in cage and one in foot (2 s each); libinput's device setup
(2 s); FreeType loading the font's 4,121 glyphs, twice on a first start.
Not yet run on the device. foot warns that there is no Compose file for
`en_US.UTF-8` (dead keys, which the soft keyboard has none of). The DRM
mode's clock is the simple-panel placeholder, so wlroots reports 0.020 Hz.

## Standards: how far the port follows upstream

The C33 port is entirely out of tree, so "standard" here means the
conventions upstream asks of a new architecture and of the no-MMU and FDPIC
ports (SH, ARM, FRV, Blackfin, csky, nios2).

Userland follows them. Buildroot (an external tree, its package
infrastructure), musl and BusyBox run as FDPIC ELF with shared
libraries: `binfmt_elf_fdpic`, musl's FDPIC `ld.so` (SuperH's, with the
C33's relocations), threads with native ELF TLS through a fixed
thread-pointer slot (`C33_TLS_SLOT_ADDRESS`), 64-bit `off_t` and `time_t`.
Buildroot patches: the C33 architecture, libatomic for the C33,
libXfont2's built-in fonts, xterm's external PTY, and the Wayland stack,
which is off. Every carried patch, kernel, musl,
GCC, Buildroot and package, has a mail header (From, Subject, description,
Signed-off-by, and Buildroot's `Upstream:` on package patches). Local
programs where upstream has nothing that fits: `wr-console`, a userspace
terminal where the kernel's would be VT and fbcon.

The kernel uses the generic mechanisms: generic entry, irqdomains, a device
tree with a schema for every binding (`make -C linux dt-check`:
`dt_binding_check` and `dtbs_check` clean), the common clock framework from
`drivers/clk` with the board's oscillators as fixed clocks, pinctrl, a
DMAengine provider that runs callbacks from its tasklet, an MMC host, DRM on
the atomic helpers, and the stock regulator, GPIO-key, ADC battery and
thermistor drivers. Every driver that says `COMPILE_TEST` compiles on arm64.
The system call table and UAPI numbers are generated from
`scripts/syscall.tbl`, with `c33_set_tls` its one call of its own, and the
ABI has 64-bit time and file offsets only.

The device tree (`arch/c33/boot/dts/`) is built into the kernel; interrupts
carry their priority (`<vector priority>`), which the interrupt controller
sets. It costs about 100 KB of kernel and, in wremu on a contiguous card,
0.74 s of boot (4.64 -> 5.38 s to the prompt): device links 0.22 s
(`fw_devlink=off` would give it back; the user keeps the default),
unflattening and scanning the 6 KB blob 0.19 s (libfdt's checked accessors,
20,000 calls of 260 cycles), the tree's sysfs mirror 0.11 s, the rest in
creating devices from the tree's nodes. Named pin groups took the tree from
52 nodes to 36 and 0.10 s of that back (5.28 s); on the device the prompt is
then up at 5.21 s, with the battery, thermistor and panel as before. On the
device 2026-09-29 everything works (buttons, touch, X) and the cost is
smaller: prompt 5.30 s against 4.82, `/init` at 1.93 s against 1.36.

Where the kernel still departs:
- The port is `overlay/` copied over a pinned tag, not a patch series.
- Changes to shared code that are optimisations or conformance rather than
  the port are kept apart from it (`patches/README.md`): `perf/` holds lazy
  VT registration (0018) and the FAT cluster-chain walk (0020), `features/`
  no-MMU memory locking (0028) and the other optional generic features,
  `fixes/` the no-MMU correctness fixes that stand on their own.
  musl's and GCC's patches are grouped the same way. `MAP_FIXED`
  keeps upstream's EINVAL-first order.
- The HSDMA driver polls for completion and keeps its own lists instead of
  `virt-dma`, by measurement (README): HALT stops SPI-triggered transfers,
  and virt-dma's tasklet cost a third of a card block.
- The early LCD console is the architecture's own, not `earlycon`.

The toolchain follows them too (`host-tools/toolchain-c33/gcc/ABI.md`:
descriptors as on SH, constructor tables as on ARM, unwind tables in shared
text as on SH). ld's FDPIC emulation is the generic `elf.sc` with
parameters, as FRV's and Blackfin's are; BFD reports the C33's relocation
errors through the ordinary statuses; libgcc finds unwind tables as it does
for FRV and Blackfin; and the Linux compiler is built in the usual two
passes, the final one with shared `libgcc_s`, `libstdc++` and `libatomic`.
Where it departs:
- GCC's execute torture, `gcc.dg`, the C++ suites and binutils' suites
  pass (README, "GCC and binutils test suites"); the C++ suites' last fixes
  are checked by name, not yet by a complete rerun.
- strace, and GDB through gdbserver, run (README, "strace" and
  "Debugging with GDB"); threads are not debugged as threads (musl has no
  `libthread_db`), and a program attached to after it started shares its
  text, so takes no breakpoints.
- binutils and GCC are carried as pristine tarballs, a `files/` tree and
  glue scripts that edit shared files, with a patch series only for GCC's
  shared-code changes.
- GCC's build reads the TLS slot's address from the kernel overlay beside
  it (checked against its own copy), so it needs this repository's layout.

## What is left, in the order I would take it

The test battery ran in full on 2026-11-07 and 08, on a world built from
nothing by `linux/world.sh` (about 45 minutes): every suite gives its
documented results, and each GCC suite's `*-expected` step checks it
against `gcc-test/expected`. Step times, niced at JOBS=4: the regression
tests and dt-check 6 minutes, libc-test 11, BusyBox 19 and its Hush
follow-ups 8, the LTP sweep 15, the package suites 69, GCC's C suite 246,
g++ 153, libatomic under 1, libstdc++ about 300.
- **Since that battery** the kernel gained `patches/fixes/0046` (private
  mappings that cannot share) and libstdc++ GCC's `fixes/0012`
  (`C.UTF-8`), and the root image was rebuilt with it. Boot, app, gdb,
  core and signal tests and LTP's mapping cases passed on them; the rest
  of the battery and `card-test.py` (on a card made afresh) have not run
  on them yet.
- **libstdc++ at 256 KB, in full:** the board gives its tests 256 KB
  stacks, and only the tests that did not pass at 1 MB were rerun at
  256 KB. The next full run shows whether any other test needs more;
  `libstdc++-expected` would list it.
- **strace's own suite:** `package-suites/build.py strace` builds it (1,360
  of its 1,376 programs; 16 need 32-bit time syscalls, a dropped fallocate
  flag or a -Werror waiver) onto an ext4 image `loopmnt.bin` mounts, and
  keeps `tail_alloc`'s guard pages mapped: unmapped, the kernel reused them
  and the tests' deliberate out-of-bounds syscalls corrupted it (accept
  panicked the kernel). It is not in the default suites: 40 tests took
  5 minutes, so all 1,489 would take about 3 hours, and one boot fragments
  memory (8 of a 40-test sample's 13 failures). The decoder tests'
  checks that a pointer into a guard page gives EFAULT differ wherever
  they occur, since nothing faults (accept, bpf-success: the expected raw
  address is decoded instead), so a failure means something only if its
  diff has other lines. Next: batches on fresh boots, and a diff filter
  that sets the guard-page lines aside.
- **Not run yet, long:** GDB's testsuite.
- **Never `make all-gcc` in `build-c33-linux-musl` while a suite pass
  runs:** the relink leaves `cc1plus` missing and every compile in that
  window fails. Build a fix in a separate object directory.

For X, largest first:
- Stub the scheduler's load tracking on this single CPU: about 2.5 ms a
  frame and cheaper switches for every program, but it is a core scheduler
  patch; audit the 50-odd readers of the averages first.
- Read the X programs into the page cache in the background after boot:
  2-3 s off the first `startx`, for 3 s of card reading every boot.
- xeyes' Xt/xcb loop makes a `select`, a `poll` and several empty `recvmsg`
  a frame; one BusyBox-style binary for the X clients (0.6 MB less to read
  and hold); a smaller keymap; whether `-nocursor` should be the default.

The rest of the port, standards first (see "Standards" above):

1. **What is left of the boot's gap to bFLT** is userland starting and the
   X sockets and VTs (about 0.6 s in wremu). A `/bin/true`
   spawn/exec/wait takes about 60 ms in wremu (`runtime-bench.py
   --profile-workload exec`): two fifths in the kernel's process creation
   and teardown (the scheduler's load tracking a tenth of that, then
   per-page allocation and freeing), a third in `ld.so`, whose relocations
   are now bound by SDRAM latency at 150-300 cycles each, and a tenth in
   the program's own `.rofixup` self-relocation (3,539 words for BusyBox).
   A linker-merged GOT in place of each file's constant pool would leave
   BusyBox 2,245 distinct words.
2. **TLS and threads.**
3. **Send upstream.** The kernel's `fixes/0031`, `0032`, `0033`, `0042`
   and `0045` are mail-ready in `upstream/kernel/`, with QEMU NOMMU
   reproducers in `upstream/nommu-qemu/` on RISC-V and, for the FDPIC
   loader, ColdFire; not sent yet. `upstream/README.md` also lists
   `0021`, `0022`, `0023` and `0029` as candidates, the last two after
   rework. musl's `musl/patches/fixes/`: an FDPIC library's
   program headers for `dl_iterate_phdr` (exceptions through any shared
   library on SuperH FDPIC too), `dl_iterate_phdr` callbacks one at a time
   (the lock also needs adding to `fork`'s lock handling; the
   alternative is a lock in libgcc's unwinder cache, which is safe only
   under glibc's locking), `mmap`'s `EPERM` for `MAP_LOCKED`, C23 `va_start`,
   `shm_unlink`'s `EACCES`, `aio_cancel`'s deadlock and `wordexp` through
   `posix_spawn`. `posix_madvise`'s range check reverses upstream's
   deliberate `DONTNEED` no-op, and `SYS_fork` is defined on every
   in-tree architecture, so those two stay local. GCC
   `host-tools/toolchain-c33/gcc/patches/fixes/0004`: libgcc's and libstdc++'s
   `#if __FDPIC__` exception paths are ARM's and call
   `_Unwind_gnu_Find_got`, which only ARM defines; `0005`, the load map
   at the start of FDPIC's `dl_phdr_info`; `0012`, `C.UTF-8` in
   libstdc++'s generic locale model.
4. **fbcon/VT.** `console/wr-console.c` is a userspace terminal; the soft
   keyboard is its own program, `console/wr-keyboard.c`, a `uinput` device,
   so keys reach any program; what remains is that the terminal itself is
   not the kernel's. Measured 2026-11-01 (wremu, through Grifo): fbcon with
   the 6x8 font costs 33 KB of kernel and 7.8 ms a scrolled line against
   the console's ~2.3 ms of CPU, since it scrolls row by row comparing
   every cell (`FRAMEBUFFER_CONSOLE_LEGACY_ACCELERATION`, else it redraws
   every glyph); its one-bit console is white on black, and reverse video
   leaves cleared areas black. Panning (`pLCDC_MADD`, over a taller
   buffer) would make scrolling nearly free, but moves the keyboard
   too, which would then need the LCDC's sub-window. The pacing, blanking, and suspend
   policy in it genuinely belong in userspace. The kernel has VTs (dummy
   console only), and `wr-console` holds VT 1 in process mode, so X and
   other full-screen programs take the panel from it and give it back.
5. **The overlay as a real patch series**, and binutils' and GCC's glue as
   patch series too; it only bites when a pinned version is bumped.
6. **GDB's gaps**: threads (gdbserver sees the LWPs; without
   `libthread_db` GDB has no thread-local variables), and breakpoints in
   a program attached to (`gdbserver --attach`) after it started.
7. **`buildroot/build.sh`'s partial clean** keeps host packages and rebuilds
   the rest; Buildroot's own way is per-package rebuilds or a full clean.
8. **No-MMU memory locking (`patches/features/0028`)**: it exists for
   conformance, not the hardware; keep it or drop it.

Performance, after those:
- **The CPU is the limit on card reads**: token, check and the rest of the
  driver come to 13,000 a block and the work outside it to about 8,000,
  against the stream's 18,200, so no CPU saving can take a raw 4 MB read
  below about 2.5 s. The check is the largest part (9,760). Seven loads then
  seven stores in assembly, so that it changes SDRAM row twice per seven
  words instead of on every access, measured 9,700 on the device and no
  faster overall; its cost is the lookups and arithmetic, not the rows. The
  per-block bookkeeping (token 1,170, setup 940) is SDRAM-resident C at
  several cycles an instruction. The copy to user space is at the CPU's copy
  floor (about 4.0 cycles a byte), and the tick is 7% of the CPU when busy
  (HZ stays 100, the user's call).
- **PIO from A0 RAM** could beat the stream's 13 cycles a word, but it leaves
  DMAengine, which the user wants kept. Only if that changes.
- **Boot and X memory under FDPIC**: libraries load whole, so libraries only
  Xorg uses (pixman, libXfont2, zlib, libfontenc, libsha1) could link into
  it statically; the first exec reads libc's 487 KB of text.
- **Kernel calls**: the kernel's 2.7 MB of text is past a short call's
  2 MB reach, so it is built with `-mlong-calls`; 94% of its calls would
  fit the short form (about 88 KB) if `ld` placed stubs for the rest, which
  `elf32-c33.c` cannot yet do.
- **Slab at the prompt** (1.5 MB in wremu) is mostly sysfs (about 5,900
  kernfs nodes, half a megabyte with their names; the device tree's
  `/sys/firmware` is 258 of them) and the block layer's reserve pools
  (`biovec-max`, about 210 KB). `mmcblk0` uses mq-deadline, whose 128
  scheduler requests each carry a scatterlist and a request; `none` would
  drop them.

Done since the second round trip, emulator-tested and **not yet run on
hardware**: the contrast PWM (`drivers/pwm/pwm-s1c33.c`, timer 1, with its
CMU gate now a clock the driver holds), the lcd-class consumer
(`/sys/class/lcd/wikireader/contrast`), the buttons and power switch as
polled GPIO keys, and the uinput keyboard path. The device round trip for
these should show, in `linuxhw.txt`, `contrast:2048` and three input device
names, and on the panel: a readable screen through boot (the gate stayed on
and the PWM was adopted, not restarted), `echo 3000 > /sys/class/lcd/wikireader/contrast`
darkening it, typing still working, the history button recalling the last
command, and the power switch putting it to sleep. The third round trip
(2026-09-25) proved the contrast (Grifo's saved 2216 came through), typing
through uinput, and the switch, after a lesson: P03 idles low and is
pressed high, the firmware's interrupt polarity comment notwithstanding,
and described active-low it re-pressed itself after every resume. The
`wr.pmlog` file now records why each suspend happened and what the P0 and
P6 port bytes read, which is how that was found without serial. Still
unproven on silicon: the buttons on P60..P62 read high when pressed.

Since then: the buttons and the switch interrupt instead of being polled,
device-proven 2026-09-27. The pin controller chains key input 0 (P60..P62, a
mismatch comparator it re-arms with each state it reads) and port input 3
(P03, one edge at a time, turned round after each), and they are an ordinary
`gpio-keys` device. Idle at the prompt fell from 4.4% of the CPU to 1.0%.
On the device, check that each front button and the switch still act once
per press; `/proc/interrupts` counts them on the `s1c33-gpio` lines.

Deliberately not framework code, because no framework equivalent exists: the
suspend wake poll and the clock seeding both work around the absence of an RTC
(the schematic has one 48 MHz resonator and no backup cell, so the SoC's RTC
block has neither timebase nor standby power), and the `wr.*` console knobs are
userspace policy.

Test debt: `app-test.py` choreographs scripted typing against instruction
counts and has drifted once already. `emulator` `make test-zim-copy` fails:
it boots the file loader as a direct ELF, which wremu refuses.

## Traps

- **A headless wremu run replays exactly only with the card's timestamps
  pinned**: they set the guest's clock, which changes X's timing.
  `WR_FAT_TIME=<epoch>` pins them for the FAT helper. Then `-W ADDR` reports
  every store to an address with its pc, and `WREMU_WDT_TRACE=1` every
  watchdog kick. wremu's instruction count restarts at a reset.
- **The VM must keep one clock.** Lima's guest agent sets the Mac's time
  every ten seconds; `systemd-timesyncd` set NTP's, 0.8 s away, in between.
  Each step back could leave a later build stamp older than an earlier one,
  and make then redid finished Buildroot packages, failing to re-patch them.
  `provision.sh` turns timesyncd off.
- **A task switch must carry the PSR.** `__c33_switch_to` saved only
  registers, so a task scheduled from an interrupt's return to userspace ran
  at that interrupt's level, with the timer masked: `jiffies` stopped, the SD
  driver's timeout loop never ended and the watchdog reset the machine. It
  looked like an SD hang.
- **A stack overflow without an MMU lands in a neighbour.** twm's wrote over
  the X server's function descriptors, which surfaced as the server jumping
  into data.
  The kernel now names the program at the next exception
  (`stack overflow: sp ..., stack from ...`) and kills it; a user fault
  prints the mapping holding `pc`, `r4`, `r15` and the word at `sp`.
- **`/proc/PID/maps` names a library by its file**: musl's libc is
  `/usr/lib/libc.so`, not the `/lib/ld-musl-c33.so.1` link a program asks
  for.
- **`boot-test.sh` prints a filtered view of `boot.log`, not the log.** A new
  assertion has to be added in two places: the check list and the final display
  `grep -E`. It also once had two variables named `clock_expected`, which
  silently killed one assertion.
- **Always confirm an edit applied.** A scripted replace that did not match
  whitespace once cost a device round trip debugging a gate bit that was never
  written.
- **Check the schematic before assuming a block is usable.** The SoC has an RTC;
  this board cannot use it.
- **`reg-fixed-voltage` asks its firmware node for an under-voltage IRQ**, and a
  software node answers `-ENXIO`, which the driver treats as fatal. Use a
  `gpiod_lookup_table` for regulator enable lines.
- **Non-DT regulator lookups return `-ENODEV`, not `-EPROBE_DEFER`.** Ordering
  has no slack: the pin controller registers at `postcore_initcall` so the chip exists
  when the fixed regulators bind at subsys level, and the regulator devices are
  registered before the SD host.
- **`GENERIC_ENTRY` expects things from the arch that have no defaults:**
  `_TIF_UPROBE`, `PTRACE_SYSEMU`/`PTRACE_SYSEMU_SINGLESTEP`, `on_thread_stack()`,
  `regs_irqs_disabled()`, `arch_syscall_is_vdso_sigreturn()`, a
  `syscall_work` field in `struct thread_info`, and `HAVE_SYSCALL_TRACEPOINTS`.
- **`GENERIC_ENTRY` does not give you strace.** It makes `PTRACE_SYSCALL` work,
  but strace needs a port of its own (`buildroot/external/patches/strace`),
  and `start_thread` must leave `orig_r4` as execve's, or the exec's
  `PTRACE_EVENT_EXEC` and exit stops report call -1.
- **Clocks the core needs early must not be registered as clocks.** The timer
  gates are set through a raw accessor on purpose: nothing would hold a
  reference, and the clock core turns off every gate no driver has claimed.
- **This BusyBox has no `stat -c` and no `tail -1`.** `date -s @epoch` and
  `date -r FILE +%s` do work.
- **The C33 backend is a V850 fork, and V850's `r0` is always zero.** Here
  `%r0` is a callee-saved register. The backend printed a numeric address as
  `[%r0+N]`, and took C++ enumerators for data; both are fixed, but check for
  that assumption when anything V850-derived misbehaves.
- **libstdc++ finds backend bugs that C never reached**: C++ enumerators with
  attributes, sibling calls through half of a 64-bit value, and numeric
  addresses on paths GCC proved dead. Build it with `make -k` to see every
  failing file at once.
- **Driving the guest's own shell over UART** answers questions about userspace
  in well under a minute, against a two-minute rebuild:
  `ask-app.py 'commands'` boots through Grifo, types them,
  and powers off.
- **Grifo's ELF loader loads segments by virtual address.** A section
  linked at 0x0c00 with its load address in the image came up there, and
  the kernel's own copy from the (empty) load address then zeroed it. So
  `__iramfunc` code is linked in `.text` and copied at boot, and must be
  position-independent: no calls, no data by address.
- **Keep checks of new assembly cheap.** Mirror the loop in Python and test
  it on the host (millions of cases in seconds), then boot once with a small
  table of precomputed answers. A C reference loop in the guest ran for
  minutes.
- **Untimed card reads on the device are noisy before the watchdog daemon
  starts** (5.24 to 5.70 s for the same build): `/etc/init.d/late` starts
  it 20 s after boot, after `seedrng`, from the card. `check` waits for it.
- **`wremu` profile windows (`-y`) are in its clock's milliseconds**, which
  run about 3.5 s ahead of the guest's uptime on the launcher path.
- **wremu's `-T`/`-G`/`-N` times are instructions retired**, and the guest's
  clock runs about 1.3 times ahead of them, so a tap meant for 30 s lands
  near 39 s, possibly after the script has powered off. Keep the guest's
  shell busy well past every scripted input. `WREMU_DRAG_MS` is in
  milliseconds (60,000 cycles), not cycles.
- **Buildroot's `PKG-rebuild` recompiles but may not relink.** A program
  whose automake rule does not depend on a convenience library (kdrive's
  `Xfbdev` on `libkdrive.a`) comes out of an edited library source as an old
  binary; use `PKG-dirclean`, and grep the target binary for a
  debug string before trusting a run with it.
- **X's scheduling slice is sized for fast machines.** With the default 5-15
  ms, one arc fill used up a client's slice and the idle handler put
  half-drawn frames on the panel: `startx` passes `-schedInterval 100
  -schedMax 100`.
- **An XInput 2.0 client gets no raw motion while another client holds the
  pointer grab** (twm, for any drag it received); 2.1 and later get it.
- **twm opens menus only from buttons**: `f.menu` bound to a key does
  nothing, silently. And `RR_Rotate_0` is 1, not 0.
- **wremu's `c33_handle_irq` probe counts syscalls too**: they enter the
  kernel the same way.
- **In hush, a redirection that fails comes before the ones after it**: put
  `2>/dev/null` before `< file`. And a shell function run inside `$(...)`
  (a re-exec on no-MMU) returned empty pattern expansions; `startx` uses
  builtins only.
- **A polling loop that calls `readl(host->base + ...)` reloads `host->base`
  from SDRAM each pass**, because `readl` clobbers memory. In the SD
  driver's wait loops a local copy made no measurable difference; in a
  hotter loop, take the address into a local first.
