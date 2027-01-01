# Native C33 Linux

This directory contains the no-MMU Linux 7.4 port for the Epson S1C33E07
WikiReader. Linux executes directly on the C33. `wremu` models the WikiReader
hardware for development and regression testing; it does not run Linux under
a different guest ISA.

How far the port follows upstream conventions, and what is left, is in
[HANDOFF.md](HANDOFF.md), "Standards".

The current milestone boots the complete production-style path:

```text
mask-ROM behavior -> serial-FLASH MBR -> FAT32 file-loader
                  -> kernel.elf at 0x10040000 -> native C33 Linux
```

The same kernel is also emitted as `linux/artifacts/linux.app` for the normal
Grifo tiled launcher. In that path the card keeps Grifo as `kernel.elf`, and
the menu loads Linux at its existing `0x10040000` link address just as it loads
`nuttx.app`. Linux disables Grifo's application watchdog before bringing up
the kernel, saves the resident trap table, and hands `poweroff` and `reboot`
back through Grifo; reboot therefore returns to the launcher. The direct image
remains available as a recovery and bring-up path.

Whatever arguments the launcher's `init.ini` line carries become the kernel
command line. Grifo enters an application as `main(argc, argv)`, so the kernel
copies those strings out of the launcher's memory before anything can reuse it
and appends them to the built-in line; a later argument therefore wins over an
earlier one, and a line with no arguments still gets a console. `console=`,
`loglevel=`, `init=` and `earlycon=` are consequently editable on the card
without building anything. Grifo parses at most ten arguments totalling 256
bytes, and it is the only thing on this machine that can supply any: a direct
boot arrives with whatever the loader left in those registers, so the kernel
trusts them only when the incoming trap table says a launcher is resident.

Linux reads the SDRAM controller at boot. The same `linux.app` and
`linux.img` use the loader's address configuration on original WikiReaders
(16 or 32 MiB) and the OneChipBook (32 MiB). The Tang Primer 20K open DDR3
build reports 128 MiB in the upper half of `SDRAMC_CTL` (`0x5751`). The
lower half keeps the loader's settings, so older kernels still see 32 MiB.
Upgrade `linux.app` once on the shared card to use the extra memory with
the new bitstream. Neither the root filesystem nor the boot arguments
need to change. Check the `C33 memory` line in the boot log or run `free`.
Memory size, native video and keyboard detection are independent.

The board is a device tree, `arch/c33/boot/dts/wikireader.dts` over the
chip's `s1c33e07.dtsi`, built into the kernel (`GENERIC_BUILTIN_DTB`), since
Grifo loads the kernel alone; it has no `/memory` node and no bootargs,
which the SDRAM controller and the launcher supply. Every driver matches by
`compatible`, and each device finds its clocks, pins, GPIOs, supplies, DMA
channels and PWM through the tree's references, which also order the
probes. Each binding has a schema in `overlay/Documentation/devicetree/
bindings`; `make -C linux dt-check` runs `dt_binding_check` on them and
`dtbs_check` on the board against every schema, with the dtschema
`provision.sh` installs. The device-tree core costs the kernel about 100 KB.
The no-MMU kernel has three trees built in (`BUILTIN_DTB_ALL`).
`onechipbook12.dts` and `tang-primer-20k.dts` include the WikiReader tree
and change the model name, the clock of the core and the devices:
`/proc/cpuinfo` on the laptop shows `OneChipBook-12` and 42.95 MHz, with the
timer clock at the 60 MHz of the original. `setup_arch()` selects a tree
from the board revision straps and the features word of the FPGA.
The S1C33
interrupt controller is `drivers/irqchip/irq-s1c33.c`, an irqchip behind a
linear irqdomain whose hardware interrupt numbers are the trap vectors. The
tree names an interrupt `<vector priority>`, and the controller sets the
priority nibble of the vector's group, so no driver writes the controller's
registers; a source starts with its pending flag cleared. The trap entry
routes each vector to the domain rather than treating it as a Linux IRQ
number. The domain's
allocator prefers the hardware number when it is free, so `/proc/interrupts`
still reads in vectors. The timer and both UARTs use normal `request_irq()`
registrations visible there. Linux runs the scheduler, registers the
`ttyEP0` UART console, and runs BusyBox 1.38 as PID 1. `ttyEP0` is an nbcon
console like `drm_log`: kernel messages go out from a printer thread, with
an atomic path for panics, rather than under each `printk()` caller.
BusyBox init supervises an interactive Hush recovery shell on `ttyEP0` and a
separate framebuffer console on a Unix98 PTY.

Time comes from the 16-bit timer block through a `drivers/clocksource` driver
rather than a jiffy tick. Channel 0 counts MCLK and its inverted comparison-B
output is wired on the board to channel 5's external clock input, so the pair
is one free-running 32-bit counter; that counter is the clocksource, the
scheduler clock, and the reference `udelay()` spins against, which makes delays
independent of where the linker placed the loop. The cascade's two pins,
TM0 on P10 and EXCL5 on P74, are the timer node's default pin state in the
device tree, so the counter starts when the block probes as a platform
device, at `subsys_initcall`, after the pin controller and before the card's
driver: until then, the first 0.63 s of boot in wremu, the kernel keeps time
in jiffies and `udelay()` spins, and the kernel's timestamps from then on
read 40-60 ms more than the time that has passed (the emulator's own
clock, `WREMU_UART_TRACE=`, measures boot). Channel 2 is a clock event
with both periodic and one-shot modes, so the kernel runs with high-resolution
timers and an idle tick that stops. `loops_per_jiffy` is set from MCLK instead
of being measured, and a sleeping process now wakes when it asked to rather
than at the next tick.

Under `wr.selftest`, `/usr/libexec/wr-selftest` checks the kernel's process
paths from userspace. It `vfork()`s (the asm-generic
`clone(CLONE_VM | CLONE_VFORK)` ABI), executes itself as a child, and reaps
its exit status with `wait4`: the live syscall register frame, task
creation, scheduling, exec, exit, and parent wakeup. It installs a `SIGUSR1`
handler, signals itself, and returns through the C33 `rt_sigreturn`
trampoline, which the kernel writes in the signal frame, as other no-MMU
ports do, so that a debugger can read it; the kernel saves and restores the
complete integer context, signal mask, and alternate-stack state in an
aligned `ucontext` frame on the userspace stack. Handler entry emulates the four-byte return-address push
of a normal call: `SP % 16 == 12`, with the argument base at `SP + 4`
aligned to sixteen bytes. `signal-entry.S` checks this before the C prologue,
including nested delivery on an alternate stack; the sigreturn trampoline
then runs with the return-address word already popped.
Exception entry checks an active alternate signal stack against its own
lower bound, so placing it below the ordinary stack does not trigger a
false overflow diagnosis.
Traps reach the kernel through `CONFIG_GENERIC_ENTRY`, so
tracing, seccomp, and audit see every system call and the exit path is the
generic one: a child that calls `PTRACE_TRACEME` before `execve()` must be
stepped through several `PTRACE_SYSCALL` stops before it reaches its exit
status, instead of running straight there. Last, it checks the C library's
start, `printf()`, `getpid()` and `setjmp()`/`longjmp()`.

The separate signal regression checks interrupted reads with and without
`SA_RESTART`, asynchronous return to userspace instructions with live
registers and TLS, interrupted relative and absolute sleeps, and `ppoll`.
Nested `SA_ONSTACK` handlers verify the alternate stack, `SA_SIGINFO`
payloads, `ucontext` signal masks, and mask restoration on `rt_sigreturn`.
Independently executed children are stopped and continued during timed
waits. Restart-block waits enter `restart_syscall`, preserving the original
deadline instead of starting a new relative timeout. A 600 ms sleep that
took about 958 ms before this fix now takes about 603 ms in wremu.
`ppoll` retains Linux's different behavior, excluding time spent stopped.
The same regression also runs on native Linux to check these expectations.

With a serial adapter attached, `earlycon` reports through the standard
early console from the first parsed parameter until `ttyEP0` takes over and
the boot console hands off. Alone it takes the port from the device tree's
`/chosen/stdout-path`; `earlycon=s1c33,mmio,0x300b00` names it.

The architecture draws nothing on the panel: everything there is DRM's
(below). Until the DRM driver probes, about 1.3 s into the kernel, the panel
keeps the launcher's screen, and a failure before then is reported on the
serial port only, through `earlycon`.
Once init is running, two programs share the panel: `/sbin/wr-console`, a
40-column terminal in the top 120 rows, which holds the panel as a DRM
client, and `/sbin/wr-keyboard`, a four-row touchscreen keyboard below it,
which sends its rows to the console. The console
allocates a Unix98 PTY from `/dev/ptmx` and makes the PTY slave Hush's
controlling terminal. The keyboard provides lowercase and shifted letters,
`123`/`ABC` symbol pages, Control, Tab, Space, cursor keys, Backspace, and
Enter; it is a `uinput` device, "WikiReader soft keyboard", and reports a
tapped key on it with `KEY_LEFTSHIFT` and `KEY_LEFTCTRL` around it as a
physical keyboard would, so the key reaches any program that reads evdev.
The console is the terminal's keyboard driver, since no VT carries a
terminal: it opens every evdev node that has keys and no absolute axes --
the soft keyboard, the front buttons, anything added later, which inotify on
`/dev/input` reports -- and turns their presses into bytes for the PTY with a
US keymap. The front buttons have no terminal meaning of their own and get
the three things a terminal without other keys most wants: random is an
interrupt (`^C`), search is Tab, and history is the up arrow. The power
switch cannot cut power from Linux, so it is the sleep button: the keyboard
suspends until the next touch when `wr.suspend` is set and blanks the panel
otherwise. Only a press counts as activity, so the release of the key that
blanked the machine does not wake it. Each program changes only its own rows:
the console writes its changed text rows into its `D1` dumb buffer, which
the panel scans, and the keyboard sends its key bands over a local socket
(`wr-panel.h`) for the console to write. Packed glyph writes, overlap-safe
framebuffer row moves and rotation of the Unicode cell rows keep scrolling
cheap; bounded output frames are paced when they scroll so commands remain
visibly animated instead of either repainting every
byte or jumping directly to their final screen. Pacing never sits between a
key and the first thing that key produced: the first frame of a burst is
painted immediately and only its continuation is paced, which keeps the
touch-to-shell latency the boot test bounds. BusyBox init respawns either
program if it exits; the
independent `ttyEP0` recovery shell remains available throughout.

On the OneChipBook-12 (board revision 14) the keyboard of the laptop is an evdev
node too. The `onechipbook12-ec` driver exchanges messages with the keyboard
controller. The battery, the keyboard backlight and the USB-C serial port,
`/dev/ttyOCB`, are connected to that controller too. init starts a shell on
the port through `/etc/init.d/late`, at 115200 baud. With a
physical keyboard present at console startup,
`wr-console` selects the FPGA's full output if available. On the
OneChipBook that gives the shell 85 columns and 48 rows, with each 6×8
glyph doubled to 12×16 pixels. On older bitstreams or with a keyboard
added later, the terminal grows from 15 rows to the 26 that cover the
240×208 panel. The PTY follows the terminal size. Without a physical
keyboard the console stays at 40×15 with the touch keyboard below it.

The LCDC driver checks for the FPGA video register and keeps 240×208
as the preferred mode for existing clients. Check the available modes
with `cat /sys/class/drm/card0-*/modes`. Both full-screen modes use
monochrome DRM D1 with a 128-byte pitch. A new kernel, console and
`startx` can share a card with older FPGA builds.

Suspend-to-idle works: `wr.suspend=<seconds>` on the launcher's line makes the
keyboard freeze the machine once nothing has touched it for that long, and the
next touch resumes it, and lights the panel itself on the way out: the kernel
spends that touch as its wake event, so no key arrives to do it and the
machine would otherwise resume to a dark screen indistinguishable from a dead
one. The interrupt that ends a suspend is taken as the wake event rather than
handled, so the architecture asks for software resend: without it the
character that woke the machine is never read, the receiver latches its
overrun and the panel is ignored from then on -- a machine that wakes once and
then answers nothing. The serial driver clears that state on resume as well.
The panel comes back before anything slower runs, since whatever the resume
path does next is time the screen spends dark; `wr.pmlog` asks the console to
append the interrupt tables either side of each suspend to `linuxpm.txt`, which
is the only account of a wake a device with no serial can give, and is off by
default because writing a card is slow enough to feel. A slow timer channel
stays armed across the freeze,
because suspend-to-idle stops the tick and then halts, which assumes the core
leaves HALT for whatever interrupt is meant to wake it; the HSDMA completion
cause demonstrably never woke it on silicon, so the core is brought back every
`s1c33_wake=<seconds>` to take whichever wake interrupt is already pending.
`s1c33_wake=0` removes the poll. With it removed the device still wakes on the
first touch, so this core does leave HALT for that cause and the poll is
insurance against the ones it might not, the way it ignores an HSDMA
completion; it is slow for the same reason. It is off unless that argument is given, because a
machine that suspends without a working wake source needs its batteries pulled.
UART1 carries the standard `wakeup-source` property, so the serial driver arms
its receiver as a wake interrupt instead of suspending the port, and the
interrupt controller advertises `IRQCHIP_SKIP_SET_WAKE` because nothing powers
it down. Deeper states are not offered: no `suspend_ops` is registered, since
those need the SDRAM parked in self-refresh by code running from internal RAM.

The board carries one 48 MHz resonator and no backup cell, so the RTC block in
the chip has neither a timebase nor standby power and this machine cannot keep
wall-clock time at all. Early userspace therefore sets the clock from the date
on the image it just booted, which makes everything the device writes stamped
no earlier than its own install instead of 1970, and says so plainly when the
card offers nothing better than the FAT floor.

Every one of the 256 traps has its own entry and stub, generated rather than
listed. The table used to name only the vectors the port happened to use, so
the first interrupt from a timer channel added later reported itself as vector
255 and panicked; an unexpected interrupt now says which one it was, and the
fault dumps the interrupt controller's flag and enable registers so the cause
is visible rather than inferred.

The panel is registered with the Linux input subsystem as a 240x208
absolute touchscreen, found by its name rather than by event number since the
buttons register first, reporting `ABS_X`, `ABS_Y`, and `BTN_TOUCH`. Its UART1 transport is a second S1C33 serial-core port connected
to the touchscreen through Linux's tty-backed serdev layer. The input driver
therefore contains only the controller packet parser and evdev reporting; UART
registers, baud programming, buffering, and interrupts belong to the serial
driver. The board device tree describes the touchscreen as a child of UART1.
Upstream serdev enumerates that child, matches its `compatible` property
against the driver's normal OF table, and binds it through the driver core.
The node also carries the standard `current-speed` and touchscreen dimension
properties consumed by the driver. Keyboard geometry, labels, press state, and
character translation are entirely userspace policy: the touchscreen driver
does not know about keys or TTYs.

The three front buttons on P60..P62 and the power switch on P03, all of
them pressed high, are a `gpio-keys` device in the device tree,
reporting `KEY_F1` (random), `KEY_SEARCH`, `KEY_BACK` (history) and
`KEY_POWER`. They interrupt through the port block: key input 0 compares
P60..P62 with a stored pattern, and port input 3 watches P03 for the edge
opposite its level. The switch's polarity came from the board: described as
active-low, every resume reported a fresh press, because a suspend releases
all keys and the next report re-reads a pin that was never released, and
the machine slept again four seconds after each wake.

Pins belong to `drivers/pinctrl/pinctrl-s1c33.c`, a pin controller for ports
0 to 9 that is also the GPIO chip for ports 0 to 6. Every pin is a group of
its own with the manual's functions for it (`pins = "P11"; function =
"tm1";`), and a peripheral's pins are also a named group whose function
gives each pin its signal (`groups = "spi"; function = "spi";` for P65 to
P67), one node for the state instead of one a pin. The driver core
applies each device's default state before its probe, and requesting a
line as a GPIO selects its port function, so nothing else writes port
registers. The SPI flash's chip select, which shares the card's bus, is
held high by a GPIO hog. The generic `output-low` configuration parks a pin as a port output,
which is how the SD host holds its clock still.

The panel's contrast is a PWM: the firmware runs timer 1 at MCLK/4096 with
comparison A as a 12-bit contrast number, 0 lightest and 4095 darkest, and
leaves it running. `drivers/pwm/pwm-s1c33.c` drives one timer channel as a
PWM chip, adopting the running configuration rather than restarting it and
moving only comparison A when the period is unchanged so the output keeps its
phase; it never touches the ADVMODE and PAUSE registers it shares with the
clocksource. The panel driver, `drivers/gpu/drm/panel/panel-wikireader.c`
(below), consumes it through the panel node's `pwms` and exposes the
firmware's number as
`/sys/class/lcd/wikireader/contrast`, reading the value back from the PWM at
probe so a boot changes nothing on the panel. Timer 1's CMU gate is a clock
the PWM driver holds, which is what keeps the panel lit once the clock core
turns off every gate nobody claimed.

The battery and the board temperature come from the chip's 10-bit A/D
converter, `drivers/iio/adc/s1c33-adc.c`, an IIO device that converts one
channel per read against AVDD, a fixed 3.3 V regulator it takes as `vref`.
Everything above it is a stock driver wired by the tree's `io-channels`
references. AIN0 sees the two AAA cells through a 150k/1M divider, which
`iio-rescale` undoes as a `voltage-divider`, and `generic-adc-battery`
publishes the result as `/sys/class/power_supply/battery`, with
`voltage_now` in microvolts and `status` Discharging. AIN1 is a 100k NTC
thermistor under a 120k pull-up to the same rail; `ntc_thermistor` reads it
as `/sys/class/hwmon/hwmon*/temp1_input` in millidegrees. The part, a
TCT6GJ104H410, is not in that driver's tables, so the board names the Murata
NCP03WF104, another 100k thermistor with B = 4250 K. AIN2, the panel's V4
bias, is a plain IIO channel. `generic-adc-battery` treats a battery nothing
supplies as discharging rather than charging (upstream from 7.4-rc1).
The trees of the OneChipBook and the Primer are without the converter, the
battery and the thermistor, because the fabric returns fixed values for them.

The chip's watchdog is `drivers/watchdog/s1c33_wdt.c` on the watchdog core:
a 30-bit counter on MCLK that resets the chip at most 17.9 s after its last
ping at 60 MHz, with the core pinging on the hardware's behalf for longer
timeouts. Grifo arms the watchdog before it starts an application, so the
kernel stops it at entry; the driver starts it again at probe and the core
feeds it until userspace opens `/dev/watchdog`, so a kernel that hangs while
booting is reset. BusyBox's `watchdog` daemon opens it 20 s after boot,
after the random-seed save, from `/etc/init.d/late`, which `init` starts
after the consoles since an exec during boot costs the console time: it
pings every 30 s with a 60 s timeout, so a stuck userspace resets
the device after a minute and a stuck kernel after 18 s, and a clean
shutdown stops it with the magic close. Suspend-to-idle is a halt, during which the counter
keeps running, so the driver stops it across a suspend. Only the reset output
is used; the NMI output, `#WDT_NMI`, is P63, which is wired to the power
logic. The watchdog is also the restart handler, so `reboot` resets the chip
when there is no launcher to return to.
Two controls stop the panel: the controller's power-save field, which the
display driver writes, and the display-enable line, an ordinary GPIO on the
panel's own node that `drivers/gpu/drm/panel/panel-wikireader.c`, a
`drm_panel`, raises and drops. The controller reaches the panel through the
device tree's OF graph (`port` to `port`) and wraps it in DRM's panel bridge
and bridge connector, so the panel is enabled after the CRTC starts scanning
and disabled before it stops, as a panel without the line fades rather than
clears. The line does not sleep, which lets the panic path light the panel
from the panel's own `enable`. A CRTC switched off therefore turns the
display off, and because
no kernel console blanks the screen on a machine that runs from two AAA
cells, the keyboard does it, through the console, which holds the CRTC, since
the touchscreen is both what keeps the machine busy and what wakes it: it
powers the panel down after `wr.blank=<seconds>` with no touch or button, and
keeps the panel on for `wr.blank=0`. Idle means no input, as for the kernel's
own console blanking. The touch that wakes the panel types nothing, and while
the panel is dark the keyboard grabs the buttons (`EVIOCGRAB`), so neither
does the press that wakes it. The launcher's `init.ini` line carries that number, so the idle
timeout is a card edit.

The panel is a DRM device, `drivers/gpu/drm/tiny/s1c33-lcdc.c` in the
overlay, `/dev/dri/card0`. The controller can scan any word-aligned memory
from its main window's start address, so a
framebuffer in the panel's own format, DRM's `D1` (a bit a pixel, the leftmost
in the high bit, set for black), is scanned where it is, and a page flip is a
register write. An `XRGB8888` or `RGB565` framebuffer, which is what modern
clients draw, is converted where damaged into the driver's own `D1` image,
which is then scanned. Every image is in SDRAM: the controller's internal
video RAM is the kernel's A0 RAM (below). There is no fbdev: no
`/dev/fb0`, no fbdev emulation (the driver has the standard hooks, which
compile away without it). Every program on the panel is a DRM client with a `D1` dumb buffer,
scanned in place: the console (`console/wr-drm.h`: the connector, a dumb
buffer added as `D1`, its mapping, and atomic commits that show it or
switch the CRTC's `ACTIVE` off) and X's modesetting driver. Without an MMU nothing could see
writes through a mapping, so a buffer that is scanned where it is, written
directly, is the only kind that needs no telling. The console and X hand
the panel over with the VT: the program leaving drops DRM master before it
releases its VT, and the one arriving takes master and sets its buffer.
Until the console sets its buffer the panel keeps the launcher's screen.

DRM's own clients draw on the panel too, one bit a pixel
(`patches/features/0039` and `0040` teach `drm_draw`, `drm_panic` and
`drm_log` `R1` and `D1`). A panic draws DRM's panic screen into the
driver's own image, whatever was on the panel, and
the driver points the controller at it and lights the panel without
sleeping. `drm_log` (`console=drm_log`, ahead of the serial port on the
built-in command line) prints the kernel's messages at the console
loglevel, which is warnings unless `loglevel=` says otherwise, and shows
them whenever no program holds the panel: when the console exits, for one.
It prints from a thread, which on this non-preemptible kernel first runs
once something sleeps: on the device that is during boot, white text on
black over the launcher's screen until the console takes the panel, and
in wremu, whose card answers at once, only once userspace has started,
by when the console is taking it. `patches/fixes/0041` keeps its buffers
when userspace held the panel at its first setup, so that letting the
panel go shows them.

The card ROM and MBR load `kernel.elf` with the S1C33E07 still running from
its 48 MHz OSC3 reset clock; the 60 MHz PLL setup normally belongs to Grifo,
which this boot path replaces. `drivers/clk/clk-s1c33.c` reads the live CMU
clock selection and publishes MCLK through the common clock framework, its
rate following from its parent, the board's 48 MHz or 32.768 kHz
oscillator (fixed clocks in the device tree), with the clock-management
unit's peripheral gates as its children. It registers from `time_init()`
(`CLK_OF_DECLARE`), so the timer block, which starts there, takes MCLK and
its four channels' gates as clocks like every other driver, and its
cascade's pins from the pin controller. `udelay` takes MCLK's rate from the
timer.
This also keeps a kernel entered by already-running firmware correct if that
firmware selected the PLL first. UART initial speeds and the touchscreen
link's receive-only wiring are firmware properties, so the serial driver has
no private platform data or board-supplied register encodings.
The compact defconfig also enables the kernel's section garbage collection;
unused code and data from generic subsystems are discarded while C33 retains
its faster short-call model.

`arch/c33/configs/wikireader_defconfig` is `make savedefconfig` output, so
it holds no comments; the choices in it that are not plain hardware support
are these:

- `CONFIG_HZ_100`: a 100 Hz tick.
- `# CONFIG_COMPAT_32BIT_TIME is not set`: 64-bit time only, as musl is
  built, so no time32 system calls.
- `# CONFIG_KALLSYMS is not set`: no symbol table, which is about 185 KB of
  `linux.app` and 0.14 s of Grifo loading it at every boot. Stack traces
  print bare addresses; look them up in `vmlinux` or
  `artifacts/vmlinux.map`.
- `# CONFIG_RD_* is not set`: the initramfs is linked in uncompressed.
  Grifo loads the extra bytes faster than the kernel can inflate them, and
  there is no external initrd to decode.
- `# CONFIG_LEGACY_PTYS is not set`: Unix98 PTYs only. The 256 legacy BSD
  pairs cost 5.5 s of device registration at boot, and nothing opens them.
- `# CONFIG_MQ_IOSCHED_DEADLINE`, `KYBER` and `BFQ is not set`: one SD card
  behind SPI, so no I/O scheduler. mq-deadline's 128 scheduler requests,
  each with its scatterlist, held 130 KB, and a 4 MB read takes the same
  2.9 s without them.
- `CONFIG_LOG_BUF_SHIFT=13`: the whole boot logs about 5 KB. The ring's
  record tables are sized from this and are initialised data, 100 KB of
  them beside a 32 KB ring at 15, so every doubling adds to RAM and to what
  Grifo loads from the card.
- `CONFIG_CONSOLE_LOGLEVEL_DEFAULT=4`: a stock unit is a touch panel with
  nothing on the serial port. The whole boot log at 115200 baud and drawn
  by drm_log took the prompt from 4.8 to 5.6 s in wremu: the printer
  threads take turns with the boot on one CPU, and the serial one polls a
  one-character transmitter. Warnings still show; `loglevel=7` on the
  `init.ini` line brings the rest back.
- `CONFIG_INIT_STACK_NONE`: kernel stack variables are not zeroed on entry.
  Zeroing them is a hardening measure against leaking them, paid for with a
  memset in every syscall's frame (select's is about a kilobyte), about 2%
  of an X drag frame here.
- `CONFIG_MEMFD_CREATE`: without an MMU tmpfs is ramfs, which
  `memfd_create()` makes its files in; such a file takes no seals.
- `CONFIG_VMLINUX_MAP`: the link map, from which `a0-hot.py` chooses A0
  RAM's sections.
- `# CONFIG_POWER_SUPPLY_HWMON is not set`: the battery's voltage is in its
  `power_supply` node, with no hwmon copy.

X clients reach their server over local (`AF_UNIX`) sockets. `CONFIG_NET`
brings about 360 KB of networking core with them, which no option removes:
0.4 s of every boot in wremu, 0.27 s of it Grifo loading the larger image.

The kernel has IPv4 and IPv6 (`CONFIG_INET`, `CONFIG_PACKET` for the DHCP
client) and one network driver, `ethoc`, for the Ethernet MAC of the Tang
Primer 20K Dock (`rtl/wikireader_ethernet.sv`, with the register layout of
the OpenCores MAC), with phylib and the Realtek PHY driver for the RTL8201F
on the MDIO bus. The device-tree node is `disabled`: `setup_arch()` enables
it when the board-features word at `0x301AF8`, a reserved word of the LCD
controller, reads `0x5746` in the upper half and bit 0 set: the value from
an FPGA build with the MAC. `lo` is brought up in `rootstart`, with two
`ioctl` calls instead of a program. When the MAC is there, `rcS` starts
`/etc/init.d/network` in the background: a lease is requested and renewed
by `udhcpc`, and the clock is set by `ntpd`. BusyBox has `ip`, `ifconfig`,
`route`, `ping`, `ping6`, `traceroute`, `nslookup`, `ntpd`, `udhcpc` and
`wget`. `wget` transfers over TLS, and certificates are not verified;
without an MMU the TLS side runs in the `ssl_client` applet, which with
`patches/busybox/0018` of the Buildroot tree reads the response after
`wget` has shut down the request side.

`CONFIG_INET_TABLE_PERTURB_ORDER` is 8: the table of counters from which
TCP takes the source port of an outgoing connection has 256 entries,
1 KB, where the default of 65,536 is 256 KB. The larger table makes it
impractical for a web site to recognize one machine across networks by
the counters that two destinations share (Klein and others, 2022): a
protection for a roaming browser, at 255 KB of every boot here.

The root image also has curl for HTTP and HTTPS, on OpenSSL with the
certificate bundle of `ca-certificates` (certificates are verified), and
the SSH client of Dropbear, `dbclient` or `ssh`, with `scp`. Dropbear
takes X25519 and Ed25519 from Monocypher, a static library with a field
arithmetic of ten 32-bit limbs (`package/monocypher`, a Dropbear option in
`buildroot/patches/0037` and `patches/dropbear/0001`): the built-in
TweetNaCl code multiplies 64-bit limbs and takes 3.55 s for an X25519
operation at 60 MHz, 12.4 s for an Ed25519 verification and 6.2 s for a
signature, against 0.22 s, 0.31 s and 0.13 s. Three more settings are in
`external.mk`: `fork()` of musl links and then fails without an MMU, so
the configure result is set to the `vfork()` path; the stack is 64 KB,
because the ML-KEM-768 code reaches 52 KB of it and the kernel killed
`dbclient` on the default 32 KB; and sntrup761x25519 is left out, because
`dbclient` sends the key pair of the first key exchange in its list with
the first packet, and that key pair takes 34 s in every connection. The
post-quantum mlkem768x25519 is then first, followed by P-384, P-521 and
X25519. Together these add 7.5 MB to
the image, 5.6 MB of it OpenSSL. The
OpenSSH client also runs without an MMU, with Ed25519 from OpenSSL, but a
login takes 14 s: 3.6 s for each X25519 operation in its own code and
2.5 s of every start to load and set up the 3.9 MB `libcrypto`, which
needs one free block of that size.

On a WikiReader the network is unused, and the cost is RAM and boot time:
1,190 KB less available at the prompt (792 KB of kernel image, the rest
tables allocated at boot; IPv6 is 356 KB of the total), and the prompt
0.76 s later in wremu, 0.3 s of it in the kernel and the rest Grifo loading
the larger image. `make -C linux net-test` boots with the MAC of wremu
(`WREMU_ETHERNET=1`) and checks the lease, a ping, `wget` of a 1 MiB file
(2.2 Mbit/s) and of a page over TLS (14 s, nearly all of it CPU time in
`ssl_client` for the handshake). curl fetches a page over TLS in 5.5 s
with the test certificate trusted, most of it 5 MB of libraries read from
the card, and exits with status 60 without it. `dbclient` runs a command
through an `sshd` of the host in 2.9 s with mlkem768x25519 and Ed25519
keys on both sides, 1.6 s of it the two ML-KEM operations (2.2 s with
curve25519-sha256; an ECDSA P-256 host key adds 2.4 s and an ECDSA user
key 4.2 s, in libtommath; with the DDR3 cache of the Primer build the
first login takes 0.84 s on the board model). The test sets the date of the guest first: the
WikiReader is without a battery-backed clock, and until `ntpd` has reached
a server a certificate is "not yet valid". It then boots without the MAC
and checks that `eth0` is absent.

The Dillo web browser (3.3.0, on FLTK 1.3.11) is in the image for the FPGA
boards with the MAC, a 1024×768 output and more than 32 MiB:
`startx dillo URL` runs it alone on the display, and the root menu of the
default desktop has a Dillo entry. Both packages depend on an MMU in
Buildroot because of `fork()`; `buildroot/patches/0038` lets them build
with musl, and `buildroot/external/patches/dillo/0021` starts `dpid`, the
plugins and `wget` with `posix_spawn()`. FLTK had image converters
for 8 to 32 bits a pixel and ended the program on a one-bit display;
`patches/fltk/0004` adds one-bit converters with Floyd-Steinberg error
diffusion, which every image and toolbar icon goes through. Text is the
DejaVu Sans and Sans Mono fonts through Xft, without antialiasing and with
full hinting (`board/wikireader/overlay/etc/fonts/fonts.conf`; the first
start scans the fonts into `/var/lib/fontconfig`, 7 s). On one bit a color
is black or white, whichever gray level is nearer, so the gray text of a
page vanished on a light background: `/root/.dillo/style.css` makes every
element black on white. The stack is 256 KB; the front page of Hacker News
used 38 KB of it. The image is without the certificate bundle
(`board/wikireader/post-build.sh`): Dillo read all of it at each start,
11 s of CPU time, and OpenSSL finds a root certificate in the hashed
directory, `/etc/ssl/certs`, which is also the only default of curl now
(`--without-ca-bundle`). The browser, FLTK, the image libraries and the
fonts add 4.6 MB to the image, and X with Dillo on a page holds 21 MB of
RAM.

`make -C linux browser-test` boots wremu with the MAC, the 1024×768 output
(`WREMU_VIDEO=1024x768`) and 128 MiB, loads a page with a PNG and a JPEG
image from the host, taps the link on it, and opens a `file:` URL, which
`dpid` and the file plugin serve; `screen.pgm` in
`artifacts/browser-test` is the frame at the end. In wremu, where every
load and store waits on the SDRAM of the WikiReader, the test page is
complete about 45 s after `startx dillo URL` on a fresh boot: 18.6 s of
CPU time in Dillo, 8.5 s in the X server, and 10 MB of libraries read
from the card at about 1 MB/s. A click on a link to a small page costs
1.5 s of CPU time. The front page of Hacker News over TLS 1.3, with the
chain of three P-384 signatures verified, is complete after about 75 s
(39 s in Dillo, 15 s in the server). The DDR3 cache of the Primer build ran the SSH login
3.3 times faster than wremu on the board model.

The kernel also has virtual terminals,
with only the dummy console behind them: they draw nothing, and kernel
messages stay on the serial port. They decide which full-screen program owns
the display, as on a desktop. Registering all 63 VT devices at boot took
0.45 s, about 7 ms a device in sysfs and devtmpfs, so `patches/perf/0018`
registers a VT's device when the VT is allocated, with one character device
for all of them; `rootstart` makes `/dev/tty1` to `/dev/tty12`, so a VT opens
by number before it exists. VTs cost about 0.2 s of boot.

Everything on the root filesystem is FDPIC ELF with shared libraries (see
`host-tools/toolchain-c33/gcc/ABI.md`), loaded by `binfmt_elf_fdpic` and
musl's `ld.so`, which is its `libc.so`. Each module, the program and every library, has a text
segment with no absolute address in it and a data segment of its own, which
its code reaches through `%r15`. A call into another module goes through a
function descriptor, its entry point and its `%r15`. The kernel maps each
module's text read-only, and no-MMU Linux lets read-only private mappings of
one file overlay each other, so every process running BusyBox, or linking
libc, shares one copy. The system is on ext4, which cannot map files
directly, so the first use of a module reads its whole text into RAM: libc's
480 KB is read at the first exec of the boot, where a static program read
only the parts it used. The BusyBox suite checks that PID 1 and a child map
the same `/bin/busybox` and `libc` text.

A library's own addresses are most of its relocations -- libc has 1,212 of
them, redone in every process -- so they are `R_C33_RELATIVE`, which the
linker puts first in `.rela.dyn` and counts in `DT_RELACOUNT`, and `ld.so`
runs them through a loop of their own that relocates an address with one
comparison instead of a search of the load map. The others go through a
loop that makes no calls, so its state stays in registers, as long as their
symbol has been looked up; a symbol named by many relocations, such as
`__stack_chk_guard` in 218 of BusyBox's, is looked up once a module, into a
256-entry table on the stack (libc's relocations name 59 of its 1,687
symbols). TLS relocations reuse the same cache, including symbols at offset
zero: libc's 401 references to `errno` need just one lookup. `ld.so` is
built at `-O2`, whose loops branch once an iteration. Single-threaded
`/bin/true` spawn/exec/wait takes about 54 ms in wremu, half of it in the
kernel's process creation and teardown.
Calls through the `.plt` are bound at their first call.
Libraries bind as ELF has them, without `-Bsymbolic`: a program may define a
function a library also defines, and the library then calls the program's. Without an MMU there is
nothing for RELRO to protect, so the image is built without it, which would
otherwise bind every call at exec.

A program's stack cannot grow without an MMU: the kernel allocates the size
the link asks for, in `PT_GNU_STACK`, whole at exec. The compiler asks for
32 KB. 16 KB was too little for the X clients,
since a lazily bound first call adds `ld.so`'s resolver at whatever depth it
happens. An overflow writes silently into whatever lies below the stack --
twm's overwrote the X server's function descriptors -- so the kernel checks
the stack pointer at each exception from an FDPIC program, names the program
and kills it if the exception frame would land below its stack.

The kernel's own `/init`, `rootstart`, has no C library but is a static
FDPIC program all the same (`initramfs/build-freestanding.sh`): its entry
point relocates it with `initramfs/self-reloc.c`, as musl's `crt1` does,
and its system calls are veneers of its own. The kernel has no other binary
format.

## macOS and Linux responsibilities

The macOS host owns the checkout, Lima orchestration, `wremu`, fixture
generation, and artifact inspection. A small ARM64 Debian Lima VM builds the
C33 cross-toolchain and kernel because Linux Kbuild and the historical C33
toolchain are most reliable on a real Linux userspace.

The VM uses Apple Virtualization.framework on Apple Silicon. Its kernel source,
toolchain build trees, and kernel output tree stay on the VM's native disk;
only port sources, build recipes, and final artifacts cross the VirtioFS mount.
This avoids putting a Linux kernel build tree on macOS APFS or VirtioFS.

## One-time setup

From the repository root:

```sh
make -C emulator
make -C linux vm
make -C linux provision
make -C linux fetch
make -C linux toolchain
```

`provision` installs the Debian build prerequisites. `toolchain` builds two
Linux-hosted GCC/binutils toolchains into one prefix; it does not reuse the
Mach-O executables under `host-tools/toolchain-c33/work`:

- `c33-epson-elf-` is the bare-metal compiler, used for the kernel.
- `c33-linux-musl-` is the userspace compiler, for C and C++. It defaults to
  `-mc33pe -mfdpic` with short calls, which reach any module under 2 MB (the
  largest, Xorg, is 1.3 MB), defines `__uClinux__`, and links FDPIC
  executables against musl's shared library in its sysroot, with
  `/lib/ld-musl-c33.so.1` as the interpreter; `-static` links a static FDPIC
  program and `-shared` a library. `-Wl,-z,stack-size=<bytes>` sets a
  program's stack.

The userspace compiler is built against the kernel's UAPI headers and
musl's headers, so `fetch` comes first.

The tests boot Grifo, `init.app` and the MBR flash from `samo-lib`. Build them
with the repository's normal firmware targets if they are not present.

## Core dumps and host symbolization

`c33-linux-musl-gdb` (`host-tools/toolchain-c33/gdb`) reads these cores, with
the unstripped files Buildroot and `debug/build.sh` leave in
`linux/artifacts/symbols` as its sysroot:

```sh
c33-linux-musl-gdb -ex "set sysroot linux/artifacts/symbols" \
    linux/artifacts/symbols/mnt/sd/crashtst.bin linux/artifacts/crashes/ecore.elf
```

It places the program and libc by the load maps in the core's
`NT_PRSTATUS` and its other libraries by musl's link map, and gives a
backtrace with source lines from DWARF; core-test's executable and library
crashes both resolve to their lines, through `main`. The tool below needs
no GDB.

Fatal signals now produce standard ELF32 C33 FDPIC cores. PID 1 starts with
a 4 MiB soft `RLIMIT_CORE`, inherited by services and shells. `rcS` sets
`core_pattern` to the small `/usr/libexec/wr-core` pipe helper and
`core_pipe_limit=1`, so the kernel preserves `/proc/PID` until it finishes.
The helper streams through a 16 KiB buffer directly to the SD card and saves
only the latest crash:

* `/mnt/sd/crash.elf`: registers and process memory in the kernel's ELF core format.
* `/mnt/sd/crash.map`: the crashing process's `/proc/PID/maps`.
* `/mnt/sd/crash.txt`: executable path, PID, signal, time, rootfs build ID,
  requested limit, saved bytes, and `complete`, `truncated` or `error` status.

The helper caps each capture at 4 MiB, honors smaller limits, and leaves the
previous capture alone when the soft limit is zero. Piped dumps bypass the
kernel's own size enforcement, so this cap is enforced while copying. It
drains the rest of an oversized stream without storing it. A truncated core
can still supply registers and resolve its PC, though memory near the end
of the dump may be missing. A second concurrent crash is skipped while the
collector is active. These files contain process memory; copy all three off
the card before another crash overwrites them. Disable captures in a shell
with `ulimit -S -c 0`, and restore the default with `ulimit -S -c 8192`
(BusyBox expresses core limits in 512-byte blocks).

Rootfs builds enable optimized DWARF builds, save the matching unstripped
ELFs under `linux/artifacts/symbols/` with the target's directory layout, and
remove debug sections from on-card files. musl is built with `-g`
(`--enable-debug`), which leaves its optimization as it is.
Keep the symbol directory with its corresponding `linux.img`: the host tool
rejects a rootfs build-ID mismatch. For your own SD-card programs, retain
their unstripped ELFs at the corresponding path under the symbol directory,
for example `symbols/mnt/sd/myprog`. Custom programs must match their cores
too; the rootfs ID does not identify separately copied executables.

After copying the capture off the card, run this on the Mac:

```sh
./linux/debug/core.py /path/to/crash.elf
./linux/debug/core.py /path/to/crash.elf --stack 64 --address 0x08123456
```

The tool reads the C33 register notes and executable/interpreter FDPIC load
maps, and translates shared-library addresses through the saved memory map
and each ELF's `PT_LOAD` file offsets. Segments can relocate independently;
subtracting one base address from every PC would be wrong. The host's
`c33-epson-elf-addr2line` prints function names, demangles C++, and resolves
source lines and inline calls. Use `--symbols DIR` for an archived bundle
and `--addr2line PATH` for a different host binutils installation.
`--stack` reports stack words pointing into executable mappings as possible
call sites; it is not a stack unwinder or a replacement for GDB.

`make -C linux core-test` builds crash fixtures and boots through the real
Grifo menu. It checks actual misaligned-load SIGBUS faults in an executable
and a separate shared library, resolves both fault PCs to source lines on
the host, tests zero and small limits, and requires the shell to survive
and reboot back through Grifo. Captures and reports remain in
`linux/artifacts/crashes/` for inspection. A NULL load is not a reliable
crash fixture on a machine without memory protection.

## strace

`strace` 7.4 is on the image. Its C33 port
(`buildroot/external/patches/strace/0001`) reads the registers through
`PTRACE_GETREGSET`: the number in `orig_r4`, the arguments in `r6`-`r11`,
the result in `r4`, so calls, arguments, errors, signals, `-c` summaries,
`-f` across `vfork` and threads, `-p` attach and `inject` all work.

Without an MMU, strace starts the program it traces with `vfork`.
Upstream's NOMMU mode then seizes it once the exec is under way, and on
this one-core machine the program had often run its first calls by then,
or all of them. The port has the child ask to be traced before the exec
instead, so it stops there: a trace begins at the program's first call
(`c33_set_tls`), though not with the `execve` itself. strace chooses its
NOMMU mode only when configure finds no `fork()`, and musl declares one,
so Buildroot's `patches/0007` tells it so. `card/bin/t`, which `app-test`
runs, checks a trace from the first call, a decoded call, an injected
result and `-f` over a pipeline.

## Compiling C on the device

Two C compilers are on the image, with musl's headers, the kernel UAPI
headers they use plus `<linux/fb.h>` and `<linux/input.h>` (1.3 MB in all,
chosen by `install-headers.sh`), musl's start files and libgcc
(`buildroot/external/package/wr-devfiles`).

`tcc` is TinyCC with the C33 back end in the repository's `tinycc/` (shared
with NuttX), built by `buildroot/external/package/tinycc`. It compiles
straight into memory and runs the result (`tcc -run prog.c args`), or
writes FDPIC programs and objects (`tcc -o prog prog.c`, `tcc -c`) that
link with GCC's and run as any other program. The back end and the FDPIC
layout are described in `tinycc/overlay/README.c33.md`. The code is
TinyCC's: locals live in memory, and each use loads them. Inline assembly,
TLS and over-aligned or packed types are not supported.

`pcc` is the Portable C Compiler with the C33 back end in the repository's
`pcc/` (`buildroot/external/package/pcc`), and assembles and links with
GNU `as` and `ld` (`buildroot/external/package/c33-binutils`). It keeps
values in registers: with `-O`, its code runs two to seven times faster
than TinyCC's, and within three times of GCC's `-O2`. It compiles about
half as fast as TinyCC, and `ld` links about four times slower than
TinyCC's linker: hello world takes about 8 seconds to build on the device
against TinyCC's 3. Variable-length arrays, `alloca` and TLS are not
supported. `pcc/README.md` describes the back end.

`cc-test.py` compiles and runs `cc-tests/` on the image in wremu, through
Grifo, with each compiler (`--cc tcc` or `--cc pcc` for one): with TinyCC
both with `-run` and as a program, and the two-file test from separate
objects.

## Debugging with GDB

`gdbserver` is on the image, and the host's `c33-linux-musl-gdb`
(`host-tools/toolchain-c33/gdb`) debugs through it. The line is a serial
port: in wremu, the console, which `--uart-tcp PORT` also serves on
127.0.0.1; on the device, its serial test points. On the target, quiet
the kernel console and run gdbserver on that line, in stdio mode:

```sh
dmesg -n 1; stty raw -echo; gdbserver - PROGRAM 2>/tmp/gdbserver.log; stty sane
```

and on the host:

```sh
c33-linux-musl-gdb -ex "set sysroot linux/artifacts/symbols" \
    -ex "set can-use-hw-watchpoints 0" -ex "target remote :PORT" PROGRAM
```

gdbserver speaks on its own stdin and stdout, and the program's output
goes to its stderr: given a tty to debug on, gdbserver hands that
terminal to the program, as a shell would, and then reads it from the
background, which fails. The registers are described in XML target
description features (`org.gnu.gdb.c33.core`, and for a core file
`org.gnu.gdb.c33.fdpic`, the load map addresses), which gdbserver sends
and GDB checks. There is no hardware single step or watchpoint:
gdbserver steps by breakpoints, at the places `arch/c33.c`, which GDB
shares, decodes as an instruction's next (an `ext` prefix and its
instruction, and a delayed branch and its slot, as one), and GDB watches
in software. It places the program and libc by the FDPIC load maps
gdbserver reads with `PTRACE_GETFDPIC`, and the other libraries by musl's
link map; steps through a `.plt` stub and musl's lazy resolver into the
function; unwinds out of a signal handler through the `rt_sigreturn`
trampoline in the signal frame; and follows threads, which gdbserver
traces as they are created (thread-local variables would need musl's
missing `libthread_db`). `gdb-test.py` boots through Grifo, starts
gdbserver over the console, and checks breakpoints, backtraces through a
recursion and a signal handler, `next`, `step` into libc, `finish`, a
watchpoint, a second thread, and the exit.

On C33ext, GDB also reads `org.gnu.gdb.c33.vector` from QEMU or the
MMU build of gdbserver. Use `p $v0.s[0]` or `p $v0.d[0]` for a scalar
return value and `p $v8.w` for all four words of a preserved register.
The kernel exposes the same bank through `NT_C33_VECTOR` for ptrace
and in core dumps once a thread has FP or SIMD state.

### Breakpoints

`int 3` is the breakpoint: it raises `SIGTRAP` with `TRAP_BRKPT`, and the
kernel reports the PC at the breakpoint itself, as ARM does, so a tracer
or a handler resumes by moving it on two bytes. A program a debugger
starts is traced from before its exec, so the no-MMU kernel gives it
private copies of its code and its libraries' (shared text is mapped only
for untraced processes), and `PTRACE_POKETEXT` writes breakpoints into
them without reaching any other process; one attached to later shares its
text, and cannot take them. `musl/tests/breakpoint-test.c`, run by
`app-test`, takes a breakpoint through a handler and under ptrace, where
the tracer reads it back, writes a second, and resumes past both.
`patches/fixes/0042` stops the kernel warning each time a traced program
maps a file from ramfs privately, which it does correctly.
`patches/fixes/0046` gives a private mapping that cannot share its file's
region a copy of its own: a program mapping part of its own executable, as
libbacktrace does for `std::stacktrace`, got `ENOMEM` (the new mapping lay
inside the process's text mapping) or `EINVAL` (it overlapped that region
without being a subset).

## Build and test

**NEVER BYPASS GRIFO.** Every emulator run, a test, a timing or a one-off
check, boots the way the device does: MBR, Grifo, `init.app`, then
`linux.app` from `init.ini`. Both tests below do; the direct paths run at the
48 MHz reset clock without Grifo's hardware setup and test a machine that
does not exist.

```sh
make -C linux libc
make -C linux rootfs
make -C linux build
make -C linux boot-test
make -C linux app-test
make -C linux signal-test
make -C linux net-test
make -C linux browser-test
make -C linux dt-check
```

Each of `libc`, `rootfs` and `build` runs the steps before it as well;
`make -C linux kernel` and `make -C linux image` build the kernel or the
root image alone, from what the earlier steps installed.

`fetch` puts the pinned upstream kernel, musl and Buildroot revisions
from `revisions` on the VM disk. Nothing in the VM is a source: every build
first makes the trees it reads exactly their revision plus this
repository's patches and overlay (`sync-trees.sh`, by way of
`sync-tree.py`), rewriting only files whose contents differ and removing
everything else, so an edit made in the VM does not survive a build and an
incremental build stays incremental. The kernel build leaves the final kernel
in `linux/artifacts/`, along with the stripped `linux.app` and its Tux launcher
icon. `app-test` boots the real Grifo menu in the emulator, taps that icon,
requires Linux and BusyBox to start, then uses the standard reboot syscall and
requires Grifo's watchdog reset to return to the menu.

`app-test` includes the signal regression. To run it alone against already
built artifacts, use `python3 linux/signal-test.py`; its boot log is saved
in `linux/artifacts/signal-test-run/`. `--kernel` and `--binary` select saved
builds for comparisons, and `--output` selects a separate log directory.

`libc` builds musl for the no-MMU C33 (`musl/README.md`), shared and
static, with its `ld.so`, the native asm-generic syscall ABI and 64-bit
time, and installs it with the kernel headers into the `c33-linux-musl-`
sysroot. Its link regression compiles a real `stdio.h` program both
dynamically and statically. Every program start sets its stack-protector
guard from the kernel's `AT_RANDOM`, which never waits for the random pool.

The library has POSIX threads and native ELF TLS on the NOMMU C33. Threads share
one process ID and have separate kernel thread IDs, with `CLONE_SETTLS`,
futex joins, per-thread `errno` and compiler `__thread` variables. All four
ELF TLS models work in executables and shared libraries, including modules
loaded with `dlopen` after threads have started. The general-register ABI
is unchanged: no register is reserved for TLS. GCC and libc read the
current TP inline from a reserved word at `0x00001fbc` in on-chip A0 RAM.
The compiler build copies its definition from the kernel's `asm/tls.h`,
so code generation and the kernel use the same ABI constant.
Reading the thread pointer needs neither a helper call nor a syscall;
dynamic TLS still uses `__tls_get_addr` to find its module's allocation.
The ABI and relocations are in `host-tools/toolchain-c33/gcc/ABI.md`.

Default worker stacks are 64 KB, with no guard area: stack guards cannot
protect memory on this machine. Threads use the backend's
interrupt-masking inline atomics and kernel futexes, and are part of libc.
Cancellation runs a thread's cleanup handlers and its TLS and key
destructors, but, as musl does everywhere, not C++ destructors. C++
programs that need exception handling load the shared `libgcc_s.so.1` at
startup. The unwinder discovers module frames through
`dl_iterate_phdr` and `PT_GNU_EH_FRAME` headers.
The tables, ld's sorted search table and the FDEs it indexes, are in the
shared read-only segment, PC-relative to code and `%r15`-relative to data,
and are searched as on FRV. Lookup finishes inside the program-header
callback, which musl runs one at a time; it allocates no FDE index and needs no
runtime sorting. Tables cost 12 bytes plus 8 bytes per FDE, shared between
processes. Older modules without search tables fall back to linear scanning.
The large C++ test's first throw fell from about 108 ms with runtime indexing
to about 6 ms, while repeated libstdc++ throws remain about 3.8 ms in wremu.
`libc` builds the shared runtimes after
installing libc, then installs them in the sysroot.
`rootfs` includes the runtime and matching host symbols automatically.
The post-runtime build checks that the arithmetic archive contains no
unwind objects, that the dynamic C++ test uses the shared unwinder, and that
its search tables are sorted, read-only and free of runtime relocations.
Contended spinlocks yield on this single core instead of spinning until
the scheduler preempts them; ordinary mutexes remain the usual choice.

`python3 linux/runtime-bench.py` measures mutex lock/unlock and actual
`/bin/true` spawn/exec/wait through Grifo. Its `--image`, `--kernel` and
`--binary` options allow comparison against saved builds; emulator timings
are diagnostics rather than hardware performance guarantees.
Use `--argument=--single` to leave the benchmark process single-threaded.
With `--profile-workload exec --profile linux/artifacts/exec-profile`,
capture the 32 spawn/exec/wait iterations instead of the mutex loop;
pass `--iterations 32` to `profile-report.py` for that capture.
Use `--profile linux/artifacts/mutex-profile` to capture just the marked
mutex loop, then `python3 linux/profile-report.py linux/artifacts/mutex-profile`
to attribute its instructions, MCLK cycles and fetch waits using guest
load addresses and matching ELF symbols. For exceptions, use
`--binary linux/artifacts/cxx-test --argument=--bench`; its profile window
covers repeated throws through four extra frames. Pass the same `--binary`
and `--iterations 32` to `profile-report.py` for that capture. Keep the
benchmark ELF and `linux/artifacts/symbols` from the profiled build.

`libc` builds `linux/artifacts/pthread-test`, `pthread-test-static` and
`nptl-test`, with two small TLS libraries. `app-test` runs them from the
SD card: contended mutexes,
condition variables, semaphores, once initialization, thread-specific data
and destructors, TLS initialization/alignment/isolation, thread identity,
signals, robust mutex owner-death recovery, cancellation cleanup,
contended spinlocks and exec clearing TP before libc initializes it.
The suspend regression starts two threads before s2idle, blocks on the
touchscreen without a timer, then checks their original thread pointers,
TLS values and `errno` after touch wakes the machine. The C++ regression
also throws through a shared library across repeated `dlopen`/`dlclose`.

musl has wide characters and UTF-8 throughout, with no locale data to
install: its `C.UTF-8` is built in. C11's `<threads.h>` and `<uchar.h>`,
`timespec_get`, `reallocarray` and a `struct stat` with `struct timespec`
timestamps in strict C as in every other mode are all musl's own.

The allocator is musl's default, `mallocng`, which maps its memory where
no-MMU Linux has no `brk` and gives back what a process frees
(`musl/README.md` has its costs). `musl/tests/malloc-test.c`, run by `app-test`, frees a
`memalign` block between live ones, then mixes `malloc`, `free`, `realloc`
and `memalign` at random, checking every block's contents and that no two
overlap.

The compiler is built in the two passes a cross compiler takes. The first,
C only and without shared runtimes, builds musl; `make -C linux libc`
then installs the library and runs the final pass against it
(`toolchain.sh final`), which builds C++ and GCC's runtimes with their
shared libraries, `libgcc_s`, `libstdc++` and `libatomic`, the archives
beside them, and puts the shared ones in the sysroot's `lib/` with the C
library, where Buildroot takes them for the card. `musl/tests.sh` then
builds the regression programs with it. Link programs that need
`libatomic` with `-pthread -latomic` after their objects. Buildroot
recognizes the C33 FDPIC toolchain as providing libatomic, so packages
requiring atomic intrinsics can be selected.

C++ exceptions unwind with DWARF tables, which are shared text, as SH's
are: they reach code PC-relative and data through words in the data
segment, by their offset from `__dp` (`toolchain-c33/gcc/ABI.md`), so no
process carries a copy of its own. Dynamic modules use program-header
discovery; static programs register their frames with `crtbeginT.o`. A
personality routine is reached through a word holding its function
descriptor. A C program carries about 500 bytes of unwind tables from
libgcc. C++ also carries unwind tables, vtables, typeinfo and locale tables.
C++ uses the shared unwinder. Ordinary arithmetic helpers remain in the
static libgcc archive. Threads call pthreads directly, which musl's libc
holds (`GTHREAD_USE_WEAK` is 0 in `c33/linux.h`). Atomics of up to 4 bytes are
inline and lock-free, masking interrupts around their read/modify/write.
The runtime supplies 64-bit operations, which mask interrupts in the same
way for an address that is a multiple of 8 and are lock-free there. An
`_Atomic` or `std::atomic` object of 8 bytes has that alignment. The runtime
also supplies generic aggregate load, store, exchange and compare-exchange.
These, and 64-bit operations at other addresses, use a pthread mutex and
report that they are not lock-free; do not use them in signal handlers or
assume the locks synchronize separate processes. This provides C11
`_Atomic uint64_t`, C++ `std::atomic<uint64_t>` and wider atomic records,
without requiring an MMU.

`libc` also builds `linux/artifacts/atomic-test`, run from the card by
`app-test`: 64-bit arithmetic and bitwise operations, compare-exchange
success and failure, carry across the 32-bit boundary, lock-free queries,
and four threads contending on counters and a 24-byte aggregate spanning
the runtime's lock-table boundary. The C++ test includes contended 64-bit
`std::atomic` operations, initialized `thread_local` values and destructors,
and cancellation through a blocked semaphore wait with RAII cleanup.

Local IPC is available through POSIX shared memory and message queues and
System V shared memory, semaphores and messages. `rootstart` mounts
`/dev/shm` and `/dev/mqueue` with sticky, world-writable directories and
`nosuid,nodev`; `fstab` records them too. The NOMMU kernel uses its small
ramfs-backed implementation for `tmpfs`, including shared mappings. It has
no swap or tmpfs size quotas: allocate bounded buffers, truncate a new
shared-memory object to its final size before mapping it, and unlink it
when finished. A shared mapping needs contiguous physical memory, so it
can fail under fragmentation even when total free memory looks sufficient.

C33 implements `mlock`, `munlock`, `mlockall`, `munlockall` and `mlock2`
in the no-MMU kernel. RAM is already resident; these calls validate ranges,
enforce `RLIMIT_MEMLOCK`, track locks per process, and prevent `MS_INVALIDATE`
on locked pages. `MCL_FUTURE` also charges new mappings. Overlapping locks
are idempotent, and unmap/exec clear state. `/proc/PID/status` reports `VmLck`.
The lazy bitmap costs 1 KiB per locking process on the 32 MiB machine.
Applications compiled with the old inline libc no-ops must be rebuilt, and
the new libc wrappers require the matching kernel. The LTP coverage and
remaining limitations are documented in [ltp/README.md](ltp/README.md).

Repeated no-MMU mappings of the same physical range retain separate ownership
records. Each unmap removes one record; the last clears the mapping and locks,
and process exit releases every remaining record and callback. The kernel
enforces `/proc/sys/vm/max_map_count`, including these exact aliases.
Nonidentical overlapping mappings return `ENOMEM` while preserving the live
mapping; `/proc/PID/maps` shows each physical address range once.

Link programs using `shm_open` or `mq_*` with `-lrt`. System V IPC is in
libc; BusyBox provides `ipcs` and `ipcrm` to inspect and remove its objects.
The C33 libc patch makes the split-time kernel IPC structures match its
64-bit `time_t` ABI, and converts timestamps only for successful stat
commands, avoiding writes beyond the shorter information structures.
NPTL supplies process-shared POSIX mutexes, condition variables and
semaphores through kernel futexes; place the objects in genuinely shared
memory. The process-private libatomic fallback remains unsuitable for
cross-process synchronization.
The kernel patch forwards the backing file's NOMMU mapping capabilities
through the System V shared-memory wrapper; without it `shmat` rejects
the ramfs-backed segment with `ENODEV`.

`libc` builds `linux/artifacts/ipc-test`, which `app-test` runs from the
card. Two independently executed processes perform 64 round trips of a
4 KB buffer through each shared-memory API: POSIX queues synchronize one
exchange and System V semaphores the other. It also checks zeroed memory,
close-on-exec, unlink/removal while mapped, IPC statistics and time64,
three-argument and integer-argument `semctl`, message priority ordering,
nonblocking and timed receive, and information-buffer bounds. The
one-bit X server keeps MIT-SHM disabled. The
[KV260 MMU desktop](../kv260/README.md#shared-images) enables it.
Two independently executed processes also perform 64 round trips using
process-shared pthread mutexes, condition variables and POSIX semaphores.

`libc` also builds `linux/artifacts/cxx-test`, which `app-test` runs from the
card after the thread test: exceptions through 40 frames with callee-saved
registers restored, through a 3 KB frame, rethrown, carried in an
`exception_ptr`, and thrown inside libstdc++; `bad_alloc`; RTTI and
cross-casts; static construction; iostreams, containers and `shared_ptr`;
and four threads throwing and catching concurrently under a mutex.

`rootfs` builds the root filesystem with Buildroot (master, `revisions`) and leaves it as
`linux/artifacts/linux.img`, a 96 MB ext4 image with 4 KB blocks and no
metadata checksums; the system takes about 45 MB of it and the journal 4,
which leaves 47 MB for the home directory and what the tests stage. It goes on the card's FAT partition beside `linux.app`
(512 MB on the test cards),
in one piece: every read into it walks its FAT chain, and on a card whose
free space is scattered the chain jumps about the FAT, which the device
measured at 1.3 s of every boot (6.05 s to the prompt against 4.76). A
partition freshly formatted with `newfs_msdos` and given `linux.img` first
keeps it contiguous, and a new image written over it in place keeps its
clusters (`dd if=linux.img of=/Volumes/WRBOOT/linux.img bs=1m
conv=notrunc`, where `cp` may reallocate it); `card-boot.py` boots wremu, through Grifo, on a `dd`
copy of a card's partition to see what it does.

The kernel's own initramfs holds only `initramfs/rootstart`, a 2 KB
freestanding program, and the device nodes it needs before devtmpfs. It
waits for the card and mounts it with `usefree`, trusting the card's own
free-cluster count; otherwise attaching the loop device has FAT read and
scan its whole allocation table. There is no RTC with a backup cell, so it
sets the clock from the newest of `linux.img`, `linux.app` and `kernel.elf`
before anything is mounted read-write. `linux.img` changes whenever the
system writes, so the clock carries on from the last session. It then attaches `linux.img` to `loop0`
with direct I/O, so ext4's reads neither start the FAT file's readahead nor
get cached twice. Every read into the image first finds its cluster by
walking the file's FAT chain, cached per file as at most eight runs of
consecutive clusters; the device's boot volume has 512-byte clusters, so
`linux.img` is a chain of 32,768. `patches/perf/0020` follows runs of
consecutive clusters within a FAT block with a load and a compare a step
(through `fat_ent_read()` a step is about 1,300 cycles, and a walk down the
whole image 0.7 s), and reads ahead the FAT blocks a walk has still to
cross, up to the readahead window, in one request: a walk down the image
crosses 256 FAT blocks, each otherwise a request of its own, with the
card taking about 0.6 ms to its data token. It mounts the image `noatime`, credits the random seed BusyBox `seedrng` saved
last time, moves the card to `/mnt/sd`
inside it, mounts `/proc`, `/sys`, `/dev`, `/dev/pts`, and tmpfs on `/tmp` and
`/run` there (each a
BusyBox exec from `rcS`, about a tenth of a second; the tmpfs mounts keep
X's log, lock and socket out of the journal that `late` checkpoints, since
the next boot would replay them, 1.6 s on the device), and becomes its
`/sbin/init`. If any step fails, it writes the
reason to the console and to `linuxboot.txt` on the card, then reboots to
the launcher. Crediting the seed makes the kernel's random pool ready before
the first program runs; otherwise the first read of `/dev/urandom` waits
while the kernel gathers jitter entropy, 3.4 s on this CPU. The seed is
renamed so that it is never credited twice. Twenty seconds after boot,
`/etc/init.d/late` runs `seedrng`, which mixes it in again uncredited and
saves a fresh one.
Shutdown does the same. A freshly built image carries a seed made at build
time. `inittab` unmounts or remounts everything read-only on
shutdown, and ext4's journal covers a power cut. Since the device is
switched off without unmounting, `/etc/init.d/late` freezes and thaws the
root after its seed save, which checkpoints the journal: a boot would
otherwise replay the last session's writes, 1.5 s of mounting on the
device, against 0.35 s now. The image has no orphan
file (`-O ^orphan_file`): mounting read its 32 blocks one at a time, each a
trip through ext4, the loop device, FAT and the SD host, 0.3 s of every
boot; orphans go in the superblock's list instead. ext4 is about 470 KB of
kernel code, which took the kernel's code past the 2 MB reach of a short
call, so the kernel is built with `-mlong-calls`.
`buildroot/patches/` adds the C33 as a Buildroot architecture, with an
external toolchain only. The `buildroot/external/` tree holds the defconfig,
the BusyBox configuration and the packages, among them `wr-console` (the
console and its keyboard) and `wikireader-system`. The latter installs `initramfs/`'s init configuration
and builds `wr-selftest`.
Buildroot builds with `c33-linux-musl-` from `toolchain`, as FDPIC with
shared libraries. Everything is compiled with `-ffunction-sections
-fdata-sections` and linked with `--gc-sections`, so a program keeps only
the functions it reaches, and a library only what it exports and they
reach. Buildroot does not notice a rebuilt C library, so every build
redoes every target package, about two minutes. The host tools (Meson,
Ninja, Python, bison and the rest) are built with the VM's own compiler and
depend on nothing of the C33's, so they are kept between builds;
`buildroot/build.sh --full` starts from nothing, about ten minutes, as a
change to a host package's options needs. The VM's CMake stands in for
Buildroot's, which took four and a half minutes to build for Ninja. A
package's `-dirclean` target and then `make -C` the output directory redoes
one package in a minute or two (`-rebuild` can leave a program unlinked
against its rebuilt libraries).

The same sources build the same `linux.app` and `linux.img`, byte for byte,
in any build directory. The kernel's build date is the tree's last commit
and its builder `wikireader@wikireader`, build 1. Buildroot's
`BR2_REPRODUCIBLE` fixes the image's dates, and the defconfig its file
system UUID and directory hash seed. Buildroot removes target run paths
only after linking, leaving the build directory's length behind in the
binary, so `external.mk` has libtool link none (no target program needs
one) and xterm is configured `--disable-rpath-hack`. The one file that
differs is `/var/lib/seedrng/seed.credit`, the random seed the first boot
credits: one every build shared would be public.

The image also carries `sl`, with ncurses and its terminfo, and Info-ZIP
`zip` (147 KB of code and 320 KB of buffers while it runs). BusyBox
provides `bzip2`, `bunzip2`, `bzcat`, `uudecode`, `tar -j`, `echo -n` and
fractional `sleep`, together about 20 KB of its shared code. musl provides
what packages ask of a C library, such as the SUSv2 to SUSv4 legacy
functions, `nftw`, `%m`, memory streams, `wordexp` and `openpty`. It has no
Sun RPC and no `getcontext`.

BusyBox 1.38.0 is an FDPIC program with an interactive `hush`, core file and
text tools, checksums, archive/compression tools, filesystem inspection, and
recovery utilities, and `hush` carries
`buildroot/external/patches/busybox/`. It is installed as
`/init`, `/bin/busybox`, and a symlink for every applet. BusyBox init
starts the consoles only once `rcS` ends, so `rcS` does almost nothing: on
this MMU-less machine every exec, and every background job (the shell
re-executes itself for one), is about a tenth of a second, and `hush`
parses a whole `if` block or function before running it. It checks for
the PTYs. With `wr.selftest` on the command line it runs
`/etc/init.d/selftest`: `wr-selftest`'s process, signal, trace and libc
checks, the display and input checks, and a Hush and
file/text/archive tool suite, then `linux.ok` and, later, the
`linuxhw.txt` device report on the card. The tests pass `wr.selftest` on the
launcher's `init.ini` line, and the kernel appends it on a direct boot, the
bring-up and recovery path. `init` finally respawns an interactive `hush` on
`ttyEP0`.

Both consoles start login shells with `HOME=/root` and read `/etc/profile`.
Hush supports job control (`jobs`, `fg`, `bg`, Ctrl-Z), aliases, 64-bit
arithmetic, Ctrl-R history search, and a directory-aware prompt. History is
limited to 64 commands and saved to `/root/.hush_history` when the shell
exits normally; a forced reboot or power cut does not save that session.
`ll` and `la` abbreviate `ls -l` and `ls -la`. `EDITOR=vi`, `PAGER=less`, and
both consoles include `/mnt/sd/bin` in `PATH`. The home directory lives in
`linux.img`, so replacing that image replaces its history and personal files.

`vi` includes search, undo, yank/marks, repeat, colon commands, and settings.
`less` includes search, marks, line numbers, and horizontal scrolling, with
its input buffer limited to 4096 lines. File tools support recursive and
sorted listings, timestamps, human-readable sizes, NUL-delimited
`find`/`xargs`, symbolic-link inspection, temporary files, checksum checking,
gzip tarballs, unified diffs and `patch`. Process and memory inspection
includes `free`, `top`, `pstree`, `pgrep`, `pkill`, `pidof`, `pmap`, `lsof`,
`uptime`, `vmstat`, `iostat`, `watch`, and `sysctl`; `stty` inspects and changes
terminal settings. These are available commands, with no extra daemons
started at boot.

`wr-console` and `wr-keyboard` are the panel's frontend. They use only
standard DRM, evdev, uinput, Unix98 PTY, devpts, process, socket and TTY
interfaces; neither contains S1C33 register access or private kernel ABI
(`wr.pmlog` reads the button ports through `/dev/mem` for its log). BusyBox
init supervises both beside the serial recovery shell. The console's
shell's `PATH` ends in `/mnt/sd/bin`, so a program copied into the
card's `bin` folder runs by name.

Its terminal is 40 columns by 15 rows and implements the Linux console as
`TERM=linux` describes it to curses: cursor addressing and movement,
insertion and deletion of characters and lines, a scrolling region, reverse
video, saving, hiding and reporting the cursor, and xterm's deferred wrap in
the last column. Tab stops are every eight columns. Colours and other
renditions are ignored, since the panel has one bit a pixel. Its input is
UTF-8: decoding survives split reads and replaces malformed sequences with
U+FFFD, preserving the ASCII or escape that interrupted them. Cells retain
Unicode scalars, with two columns for wide characters and up to two zero-width
combining marks attached to a base. Erasing, overwriting, scrolling and column
edits keep wide pairs and their marks together. The cursor is its cell drawn
inverted. Explicit Linux alternate-font and DEC graphics sequences still draw
curses borders; ordinary non-ASCII bytes are UTF-8.

The six-by-eight-pixel cells keep the kernel's original ASCII and joined box
drawing (`lib/fonts/font_6x8.c`), with a sparse Unicode supplement from X.Org's
public-domain misc-fixed 5x8: Latin, Greek, Cyrillic, punctuation and symbols.
Canonical compositions present in the font make `e` plus a combining acute
look like precomposed `é`; other supported marks overlay the base bitmap.
Unsupported glyphs, including CJK and emoji, display U+FFFD while retaining
their original one- or two-column width. This is a small bitmap terminal,
without bidirectional layout, complex-script shaping or emoji-sequence shaping.
The touch keyboard keeps its US layout; this does not add an international
input method. The keyboard labels remain X's misc-fixed 6x13.
`console/make-fonts.py` writes `console/wr-fonts.h` from the kernel source and
the SHA-256-pinned font-misc-misc 1.1.3 archive; its composition database is
Python's stable Unicode 3.2 snapshot so regeneration does not depend on the
host's default Unicode version.

Init and login shells default to `LANG=C.UTF-8`, which musl supplies without
locale archives. BusyBox uses musl's Unicode and width routines too, so Hush
editing, character counts, filename completion and console cursor movement
agree. Explicit caller locale settings remain effective. Curses is built with
wide-character support. Applications retain their own limitations: BusyBox
`vi` is still a byte-oriented editor. Escape is Ctrl+`[`.
`console/terminal-test.c` checks UTF-8, glyph rendering and terminal editing
on the build machine before the console is built.

`make -C linux unicode-test` uses the existing kernel/rootfs, builds native
C33 terminal and real interactive Hush PTY tests, and boots them through
FLASH -> Grifo -> launcher -> Linux. It checks multibyte Backspace and cursor
arrows, wide characters, combining marks, completion of a `café` filename,
and the actual DRM scanout against the host renderer pixel for pixel.
`python3 linux/console/unicode-test.py --ram 16 --output linux/artifacts/unicode-16-run`
selects the production board revision through `WREMU_BOARD_REV=8`; the default
is the 32 MiB revision. Logs, image hashes and the screenshot stay under the
selected output directory. These are emulator checks, not physical-device
qualification.

The console rotates pointers to its Unicode cell rows on scroll instead of
copying every scalar and combining mark. Ordinary one-column writes bypass
the wide-pair editing loops, and glyphs that fit within one framebuffer byte
leave the adjacent byte untouched. These changes add 120 bytes of row-pointer
storage and 368 bytes across the console and keyboard executables; filesystem
allocation and the 32 MiB image size stay unchanged.

In a matched 32 MiB wremu run through Grifo, median process CPU time for
2,000 ASCII lines fell from **6.584 to 4.564 s** (31% less), and mixed Unicode
lines from **6.982 to 5.048 s** (28% less), with identical framebuffer
checksums. The pre-Unicode ASCII renderer took **3.888 s**, so the remaining
ASCII cost is about 17%. These are three trials per workload in one boot,
without PTY I/O, panel writes or animation pacing. The profile, saved source
comparison, all-glyph and 10,000-operation differential check, native boot and
Unicode integration reports are under `artifacts/unicode-opt/`.
`console/render-bench.c` is built alongside the Unicode tests for repeatable
measurements; after `make -C linux unicode-test`, run it from the repository
root with:

```sh
python3 linux/ask-app.py \
  --file bench.bin=linux/artifacts/unicode-tests/render-bench '/mnt/sd/bench.bin'
```

The console holds VT 1 in process mode. When another program switches VTs,
the kernel asks the console first: it stops drawing (it keeps drawing into
its own copy of the screen), drops keys, and answers; when VT 1 comes back it
repaints. Its VT's keyboard mode is `K_OFF`, since the console reads the
keyboards itself. The keyboard follows `/sys/class/tty/tty0/active`: while
another VT has the panel it draws nothing, ignores touches and stops its
blank and suspend timers, and when VT 1 comes back it repaints its rows.

`startx [CLIENT] [-- SERVER-ARGS]` runs an X client on the panel: it starts
Xorg on the panel's framebuffer, the touchscreen and the buttons, which it
names in `/tmp/xorg.conf` since there is no udev to find them, with the
classic grey weave
(`-retro`), without the smart scheduler's 20 ms `SIGALRM` (`-dumbSched`),
and with 100 ms scheduling slices instead of 5 to 15: a client's requests
are served until they run out or the slice does, and on this CPU one arc
fill takes milliseconds, so the short slice ended partway through xeyes'
redraw and the idle handler put the half-drawn eyes (the old pupil cleared,
the new one not yet drawn) on the panel, waits
for its socket, runs the client, and stops the server when the client exits,
which gives VT 1 back to the console. With no client it runs twm, xeyes on
the right, and a 32-column, 12-row xterm on the left running a login shell
in the server's built-in 5x8 font, with the on-screen keyboard below it,
typing into it. The root menu's Xterm entry opens another 22-row interactive
shell, and its Keyboard entry another keyboard. The Gears entry runs
glxgears at nice 19 in an 80x64 window between the terminal and the eyes,
over the keyboard, at about 2.5 frames a second in wremu; it is not part of
the default desktop, since glxgears and Mesa hold 4.7 MB of RAM while they
run. The Dillo entry starts the web browser, for the boards with the
Ethernet MAC and the 1024×768 output.

On the OneChipBook and the Tang Primer 20K Dock HDMI build, `startx`
requests the extra mode when the LCDC advertises it. X draws each pixel
at the output resolution and uses a software cursor. The default xterm
uses the fixed font. With the keyboard of a laptop, `startx` gives it to Xorg
and leaves out the on-screen keyboard. Without one it keeps
the on-screen keyboard. Use `WR_X11_CLASSIC=1 startx` for the original
desktop, including the 32×22 xterm with a keyboard.
On the full desktop too, launch glxgears from twm's Gears menu.

| Output | X screen | Framebuffer | Default xterm |
| --- | --- | --- | --- |
| OneChipBook-12 VGA | 1024×768 | 96 KiB | 128×52 |
| Tang Primer 20K Dock HDMI | 1024×768 | 96 KiB | 128×48 |
| Earlier Primer 800×600 HDMI builds | 800×600 | 75 KiB | 96×35 |

OpenGL comes from Mesa 7.11 (`buildroot/external/package/mesa7`), the last
release with an xlib driver that dithers to a one-bit display: libGL draws
with the software rasterizer into an XImage, so the server is built without
GLX. The patches in `patches/mesa7` port the generators of the GLSL
builtins to Python 3, run a builtin compiler built for the build machine,
and let the build cap textures at 256 pixels and vertex runs at 256
vertices, so the buffers fit in the RAM. libstdc++ is linked into libGL,
which keeps the 2.2 MB shared library out of RAM.

The rest of the patches take floating point out of the hot paths, since
every float operation on the C33 is a call into the soft-float routines of
libgcc: colors become bytes from the bits of the floats, one-bit images
are written a byte at a time, the one-bit triangles are set up in
integers with a table of reciprocals for the edge divisions, the vertex
transform, clip test, projection, viewport and single-light path use
integer dot products from `mlt.w` rounded once, a repeated normal reuses
the previous normalized vector and color, a black specular color skips
the specular term, and the vertex pipeline and triangles are compiled at
-O2 under the -Os of the rest of the library.

The keyboard is xvkbd, Buildroot's package, started by `xkeyboard [WINDOW]`
with its own layout (`XVkbd-wikireader`, an app-defaults customization): the
console keyboard's four rows of ten across the bottom 88 rows, in the
built-in 6x13 font (`fixed`), black on white, 123 being xvkbd's AltGr page and staying until tapped
again. It sends keys through XTest to one window: the session's xterm is
started with `WR_XTERM_KEYBOARD=1`, and its launcher starts the keyboard aimed
at the terminal's window, in a process group of its own, so the shell runs
nothing for it; its Focus key, then a tap on a window, points it elsewhere. twm gives the focus to whatever window the pointer enters, and the
keyboard takes none, so a tap on it would otherwise leave nothing focused.
Its word-completion dictionary is not read (`dictFile: /dev/null`): loading
it took minutes on this CPU. Its messages go to `/tmp/xkeyboard.log`.
Dragging on the background moves the pointer; holding still there for 0.6 s
opens twm's menu (`buildroot/external/patches/xapp_twm`: twm opens menus
only from buttons, and a touch is its only button), whose Exit ends the
session. twm's configuration (`wikireader.twmrc`)
uses the server's built-in `fixed` font with `5x8` explicitly supplied as
its Unicode fallback, and places windows itself, since
placing one by hand is awkward by touch. Menu commands start through
`system()`, which musl does with `posix_spawn`. xeyes asks for XInput 2.2 rather than 2.0
(`buildroot/external/patches/xapp_xeyes`): a 2.0 client gets no raw motion
while another client has the pointer grabbed, and twm has it grabbed for any
drag that starts on the background or a frame. It also drops raw motion
queued behind the event it is drawing, since drawing asks where the pointer
is now. It moves the pupils along (dx, dy) over its length instead of
through `atan2`, `cos` and `sin`, which were most of its arithmetic.

Xterm 414 uses its supported `-S` mode with an externally supplied PTY.
Its 5x8 built-in font uses 1,422 glyphs from the upstream ISO10646-1 bitmap,
bounded to U+28FF with the replacement bitmap as its default glyph.
Three high ligatures and an explicitly encoded U+FFFD would expand X's dense
core-font metrics reply to about 790 KiB, needing a contiguous 1 MiB allocation
that failed after a session restart despite 15 MiB free. The bounded range's
reply fits in 128 KiB. `console/make-xfont.py` regenerates its self-contained libXfont2
patch from the same pinned archive with `bdftopcf`. No font-file reader or
FreeType is needed. Xlib's `en_US.UTF-8` locale and `C.UTF-8` alias survive
Buildroot's locale pruning. The PTY sets `IUTF8`, and xterm gets a fixed
128 KiB stack: both 32 and 64 KiB stacks overflowed during UTF-8 startup.
`wr-xorg/prepare-locale.py` limits X font-set searches to the encodings the
built-in fonts provide (Latin-1 and ISO10646); it retains upstream's complete
UTF-8 conversion definition. This avoids repeatedly searching for unavailable
legacy font encodings. twm shares identical font sets between font roles,
with references released by their last user. The 6x13 geometry remains the
same, and the explicit `fixed,5x8` list lets Unicode titles use the fallback.
The xterm launcher supplies `mkSampleSize: 0`, selecting musl's width tables
without comparing the whole BMP to xterm's built-in tables on every launch;
xterm retains its line-drawing sanity checks and later user resources can
override the default.
`buildroot/external/package/wr-xterm` installs a small launcher as `xterm`
and the upstream terminal as `/usr/libexec/xterm`. The launcher uses
`posix_spawn` to start the terminal and a helper that establishes the
controlling terminal, consumes xterm's window-ID handshake, and executes the
requested command. This avoids running xterm's `fork` child inside a shared
address space. X display, font and geometry options are passed through;
the launcher handles `-e` commands and `-hold`. An optional
`WR_XTERM_INITIAL_COMMAND` is entered through the PTY after the shell's line
editor switches to noncanonical, no-echo input. Ctrl-L clears the startup
banner and redraws the real prompt before the command is entered; the shell
executes it normally and retains it in history. The variable is removed from
the child's environment so nested terminals do not repeat the command.
For this automated-command mode, the helper notifies the parent through a
pipe after the window-ID handshake, so the parent sleeps through X startup
and checks the shell's raw-mode transition only afterward. Ordinary sessions
do not create this notification pipe.

On 2026-11-05, the full twm/xeyes/xterm/xvkbd first-command benchmark in
32 MiB wremu went from 22.26 s before Unicode to 31.83 s with the initial
Unicode setup. The font-search, font-set reuse, width-scan and launcher fixes
bring it to **25.36 s** (three fresh boots: 25.36, 25.36, 25.53 s).
The old automated launcher contributed polling overhead to that measurement.
A separate login-profile marker, with no automated command or startup polling,
measured **19.88 / 28.25 / 24.60 s** for pre-Unicode, initial Unicode and the
optimized system, respectively (one fresh boot each). That marker precedes
the first prompt; it is a different endpoint from executing the first command.
All runs booted FLASH -> Grifo -> launcher -> Linux; these are emulator
measurements, not device timings. Raw profiles, controlled trials, image
hashes and reports are under `artifacts/unicode-startup/`.

`make -C linux x11-test` uses the existing kernel and root image. It checks
the command's PTY, foreground process group, geometry and environment;
verifies that the same shell returns to its line editor after the command;
checks Unicode font coverage through Xlib, compares UTF-8 font-set output
pixel for pixel with the selected Latin/Unicode core glyphs, and checks
xterm's actual cursor report after multibyte, wide and combining text;
tests session cleanup; and boots the default
desktop, then types `touch /k` into its xterm with taps on the keyboard. It also checks the 5x8 font's actual cell size.
Reports and the screenshot are in `artifacts/x11-run/`.

Under the earlier `Xfbdev`, which draws the same one-bit shadow and takes
12% less server CPU a touch than Xorg, a drag under twm cost about 46 ms of
CPU a frame in wremu, so the eyes
follow at about 20 frames a second and a 33 Hz touch stream runs ahead of
them. The software cursor is about a fifth of that (`startx -- -nocursor`
leaves it out), xeyes about a seventh, and the kernel over a third: each
frame is about 57 system calls (xeyes' Xt and xcb make 37, most of them
reads that find nothing), 14 context switches and 10 timer ticks, and the
scheduler's load tracking, 64-bit arithmetic run 39 times a frame, is a
third of the kernel's share. The server is Xorg 26.1.0, Buildroot's
`xorg-server` with its `modesetting` driver, which talks to DRM directly, and
`libinput` (`buildroot/external/package/wr-xorg`, which also installs `startx`, the twm
configuration and the keymap, and leaves out libinput's quirk files for
named vendors' devices and other machines, which it parsed at every start;
`buildroot/patches/0006` lets Buildroot build the server without an MMU
and its input drivers with libudev-zero in place of a udev daemon). Its patches (`buildroot/external/patches/xserver_xorg-server`) let
it `vfork` where it would `fork`, load a keymap `xkbcomp` compiled at build
time instead of running `xkbcomp` (the image carries no XKB rules or
sources), keep ten events a list instead of a hundred and no motion
history (both were zeroed RAM it never touched), and let modesetting, which
took depths 15 to 30, draw one bit a pixel (patch 0007): into a shadow
copied to a `D1` dumb buffer through a table, bit-reversed (X keeps the
leftmost pixel in a byte's low bit, `D1` in the high one) and inverted
(`D1`'s 1 is dark, StaticGray's white), with bitmaps in fb's own order,
which Xorg would otherwise give any depth below 8 as for VGA planes,
mirroring every glyph. The LCD controller scans that buffer in place, so an
update is the copy alone: `D1` needs no dirty rectangles, and the
modesetting driver sends none when the kernel takes none. libinput takes the touchscreen as a touch
device, the server emulating the pointer from its touches. Against evdev,
measured on one image, it costs 400 KB and 2.5 s more to bring the desktop
up and the same CPU a tap. `fbFillSpans` finds each
span's clip band by bisection (patch 0003) instead of walking every clip
box: a shaped window such as xeyes' has a box or two a row, and the walk
was most of the cost of filling its pupils. libX11 is built without its East Asian
multi-byte charsets (`buildroot/external/patches/xlib_libX11`), whose tables
were 410 KB of every X program, and libXfont2 with only its built-in fonts
(`buildroot/patches/0003`: no FreeType or font-file readers, 575 KB of the
server). Before adding xterm, under `Xfbdev`, 3.97 MB of text was mapped: the server 1.27 MB, twm 143 KB,
xeyes 30 KB, and 21 shared libraries, each loaded whole (libX11 696 KB, libc
489 KB, pixman 384 KB, libXt 305 KB). The static programs these replaced
kept only the functions they reached, about 3.3 MB in all: with only twm and
xeyes sharing libX11, sharing does not yet pay for the whole libraries.
Startup is mostly reading them from the card.

The tree also has a Wayland session, built and measured, and left out of
the image. Earlier X startup measurements reached an initial screen in about
6 s; the full interactive-session endpoint above includes the clients and
shell setup as well. Wayland took 14 to 18 s to show a terminal in its earlier
tests. Its packages stay in `buildroot/external` and its
patches apply; to build it, add to the Buildroot defconfig
`BR2_PACKAGE_LIBUDEV_ZERO`, `BR2_PACKAGE_CAGE`, `BR2_PACKAGE_FOOT` and
`BR2_PACKAGE_WR_WAYLAND` (and leave out hwdata's PCI and USB ids); musl's
UTF-8 is built in. Then `startw` at the
console prompt starts cage 0.3, a
compositor that shows one application full screen, on wlroots 0.20's pixman
renderer and DRM backend, with foot 1.26 in it and `wlkeyboard`, the soft
keyboard, below. `startw CLIENT ARGS` runs another client. It takes VT 2,
so the console steps aside, and gives the panel back when the client exits.
cage opens the DRM device and the input devices itself, as root, through
libseat's `noop` backend; libinput finds the devices with libudev-zero,
there being no udev daemon. wlroots composites into `XRGB8888` dumb buffers,
which the DRM driver converts to the panel where damaged.

`buildroot/patches/0005` lets wlroots build without EGL and GBM (it
allocates DRM dumb buffers and renders with pixman whatever else it has),
lets seatd and libseat build without an MMU, and gives Buildroot
`BR2_TOOLCHAIN_HAS_C11_THREADS`, which fcft and foot need and musl has. In
`buildroot/external/patches`, cage and foot start their clients with
`vfork`, foot leaves out glibc's `malloc_trim` where the C library has
none, libxkbcommon maps files privately (a shared mapping of an ext4
file fails without an MMU), and cage gets the layer shell (`cage/0002`):
layer surfaces drawn above or below the application, which gets the space
their exclusive zones leave; touch and pointer reach them; they take no
keyboard focus. A keymap takes seconds to compile or write out here, so
cage compiles its one keymap once for all its keyboards and leaves a
virtual keyboard the keymap its client sends (`cage/0003`), and wlroots
keeps the text of the last keymap it wrote, for the next keyboard given
that keymap and for a virtual keyboard sending that text back (`wlroots`).

libwayland uses libffi for each message. The C33 port in `libffi/0001` supports
calls on both targets and closures on C33ext. `libffi/fp.c` exercises scalar
arguments and results, records, variadic calls and, where available,
closures. `make -C linux libffi-test` runs the FDPIC call tests through
Grifo. Its `call-overread` test requires `mprotect` guard pages.

`wlkeyboard` (`console/wlkeyboard.c`) is the console's keyboard,
`console/wr-keys.h`, which `wr-keyboard` also draws from, on a layer shell
surface 88 pixels high across the bottom of the panel with an exclusive
zone. Taps become keys of the virtual keyboard protocol, so they go to the
client with the keyboard focus. The keymap it gives the protocol is the
one the compositor sends its clients, passed on unread, so it compiles
none; the compositor tracks no modifiers for those keys, so Shift and Ctrl
go as modifier state, X's core modifiers, around the key. It draws
a bit a pixel and widens what changed into an `RGB565` shared-memory buffer.
Shared memory comes from `memfd_create`, which the kernel builds on ramfs
without an MMU (`CONFIG_MEMFD_CREATE`): such files take shared mappings but
no seals.

`wr-wayland` installs `startw`, X's misc-fixed 6x13 converted to PCF as the
font foot asks for by `foot.ini`, and a US keymap for libxkbcommon:
`xkbcomp` resolves it at build time from xkeyboard-config into one file a
component under `/usr/share/X11/xkb`, with a rules file that gives it for
every model and layout, instead of the 4 MB of sources; it leaves out the
multimedia keys but the three buttons, mouse keys and AccessX, 29 KB of
text against 51. It trims what was parsed at every start for hardware the
device does not have: fontconfig's default configuration and its templates
(fontconfig parses every template to list them), for its one
`70-wr-fixed.conf`, and libinput's quirks for named vendors' devices and
other machines, keeping its generic ones. cage
runs with `-d`, so clients draw no title bars; foot needs a UTF-8 locale or
runs no shell, and `startw` sets `LANG=en_US.UTF-8`. Without an MMU a
program's stack is what its link asks for: cage and foot get 64 KB
(`external.mk`); each reaches 44 KB starting a session.

`make -C linux wayland-test` boots through Grifo, runs `startw`, taps
`touch /w` and Enter on `wlkeyboard` and waits for the file, then reads the
panel back from the driver's scanout
(`artifacts/wayland-run/screen.pgm`). In wremu foot draws its first frame
18 s after `startw` on a fresh image and 14 s on a later start, when
fontconfig has its cache. What is left is mostly reading 3 MB of programs,
libraries and the font from the card, one keymap compile each in cage and
foot (2 s each), libinput setting up the devices (2 s) and FreeType
loading the font's 4,121 glyphs.

`drivers/mmc/host/s1c33-sd.c` powers and pin-muxes the WikiReader card slot,
identifies SDSC and SDHC cards, and exposes standard devices such as
`/dev/mmcblk0p1`. The card is the only device on the S1C33's synchronous
serial interface, so the driver is an MMC host in SPI mode that owns the
interface itself, instead of a generic SPI controller under `mmc_spi`. Its
protocol handling (commands, responses, data tokens, write handshakes, CRC
retries) follows `mmc_spi`; its transport is the controller's registers.
The stock stack was measured against it: `drivers/spi/spi-s1c33.c` is the
same interface as a generic SPI controller, polled, a byte a character by
the CPU and transfers of whole words by HSDMA at 32 bits, and
`wikireader-mmc-spi.dts` puts the card under `mmc_spi` on it
(`./mmc-spi-build.sh` in the VM builds that kernel into
`artifacts/mmc-spi/`). The system boots and runs from the card either way.
In wremu, reading `/dev/mmcblk0`:

| | `s1c33-sd` | `mmc_spi`, words by DMA | `mmc_spi`, bytes only |
| --- | --- | --- | --- |
| 4 MB, 64 KB reads | 2.88 s | 35.9 s | 32.6 s |
| 1 MB, 4 KB reads | 0.97 s | 9.9 s | 9.0 s |

Profiled over the 4 MB read, the byte path spends half its time moving
bytes one character at a time, 18% in the generic `crc_itu_t` over every
block, and about 15% in the SPI core's per-message work (statistics,
message checks, chip select, delays). With words by DMA the data moves
faster, but a generic controller cannot pad a transfer to whole words, so
it changes the character size around every block, which disables the port
and has to park SCLK through a pin-control state change each time: 16%.
Here every character is 32 bits, commands and tokens included:
outgoing bytes are packed into words behind all-ones padding, which the card
ignores, and the bytes of each word received queue up for whoever reads
next. Each data block is one HSDMA2/HSDMA3 transfer through DMAengine: the
request's scatterlist is mapped once with the DMA API, HSDMA3 fills each
block from the receiver while HSDMA2 feeds all-ones to the transmitter from
a descriptor the host prepares once and resubmits, and the CPU polls for
the end. A token lands anywhere in a word, so the words HSDMA writes are
byte-swapped and moved up to the token's alignment in one pass over the
block. Unaligned buffers are read through the byte queue.

The controller is `drivers/dma/s1c33-hsdma.c`, a DMAengine provider for
its four channels. Each channel has trigger sources of its own (only
channel 3 answers the SPI receiver, only channel 2 its transmitter), so a
request line is a channel and a trigger together, named in the board's
`dma_slave_map`. Completion is polled through the channel status, which
retires the descriptor: a CPU sleeping for the interrupt would execute
`HALT`, which on physical E07 parts stops SPI-triggered HSDMA. The status
also gives the residue of a transfer under way, from the channel's count,
and a descriptor built with `dmaengine_prep_interleaved_dma()` can hold its
memory address fixed. On this core, which fetches every instruction outside
a short loop from SDRAM, generic per-transfer code is dear, so the provider
keeps its own descriptor lists, recycles descriptors and skips register
writes that would not change anything. The card runs at MCLK/4, 15 MHz
under Grifo, as Grifo and the original firmware run it, and block CRCs are
checked unless `mmc_core.use_spi_crc=0`.

Multiple-block reads are streamed. The card sends each block's gap, token,
data and CRC one after another and simply waits whenever the host stops
clocking, so after the CPU has found the first token, the read comes in by
DMA into a 64 KB ring: the receive channel writes the wire's bytes there as
words, and the transmit channel sends all-ones from a single word in DST
RAM.
Each transfer runs to the ring's end or to the first byte not yet used, and
the next starts as soon as it ends and there is room: the CPU looks when it
should have ended, after each block, and between requests a high-resolution
timer does. A transfer running late is looked at again after a block's
time, then twice that, up to a tick: a timer firing faster than it can be
handled starved every thread, the watchdog's worker included, and the
watchdog reset the machine while X loaded. The CPU follows behind, finding each token and
putting each block in order and checking it on the way to its place in the
request, as far as the residue says has come in (a block that wraps is put
together first). Nor does the stream end with the request: the card is left
reading on and the stop command is answered without being sent. So while
the kernel copies one request's
blocks out, the next request's cross the wire, and a request that reads on
from there, as sequential reads do, finds them waiting (41 KB of them on
average in a raw read on the device). Any other request, a new clock or
power state, or an error stops the stream and sends the stop command. While
a transfer runs the idle loop polls instead of halting
(`cpu_idle_poll_ctrl()`), since HALT would drop the port's DMA requests for
good. A reader waiting for its data yields the CPU to anything else
that is ready (`cond_resched()`) instead of spinning, since the DMA fills
the ring by itself: without preemption the spin kept every other task off
the CPU for the whole of a program's load, and the X server's own start-up
waited behind its clients'. Requests are up to 128 KB. A raw 4 MB read through Grifo takes 2.87
to 2.89 s on the device (1.46 MB/s, 78% of the wire), against 3.14 to 3.20
s with a buffer that stopped at its end, 3.54 s with the stream ending at
each request and 5.1 s a block at a time; the driver's share of a block is
13,000 cycles against 16,500 on the wire. The check is
`sd_unpack_crc()`, which takes each word in wire order into the CRC four
bytes at a time and swaps and shifts it into place: about 37 instructions a
word, too long for the fetch queue, so it runs from A0 RAM (below, an
`__iramfunc`), with its 2 KB of tables there too, in about 9,700 cycles a
block on the device.

Single blocks, and cards that shift a token by a few bits, are read a block
at a time, pipelined: once block N+1's token is in and its transfer
started, block N is put in order and checked while N+1 crosses the wire.
There a block's transfer takes about 19,600 cycles on the device against
16,400 on the wire, and that is the DMA's own time, not the CPU's use of
the bus: writing to IVRAM instead of SDRAM, grouping the check's SDRAM
accesses, or checking only after the transfer did not shorten it. A
stream's words cost about 13 cycles each over the wire, so most of the
rest is a transfer getting going.
Writes and shifted blocks use the byte-at-a-time CRC, a 26-byte loop
compiled with `-falign-loops=16` so that it runs from the fetch queue, on the
same tables. The all-ones the transmit channel sends are in DST RAM, the
internal RAM DMA can read, where its reads close no SDRAM rows. Disabling the serial block
while it drives SCLK creates a real stray edge, and the block has to be
disabled to change its clock or character size. With one character size,
only a new clock rate does that, a few times a boot, and SCLK sits in the
`hold` pin state, a port output at its idle level, across it. The switch
through the pin-control core costs about 0.4 ms on this CPU, which is why it
could not stay per block: two character-size changes a block made card
reads two and a half times slower. The slot's active-low chip select is
the tree's `cs-gpios`. The
card's 3.3 V rail and the level buffer between it and the S1C33 are two
GPIO-switched fixed regulators that the driver consumes as `vmmc` and
`vqmmc`; the settling time before the buffer may drive and the off time
before the rail may return are regulator constraints rather than sleeps in a
board callback. After power-up the host resets the card until it answers
that it is idle, then hands it to the MMC core: `mmc_spi` instead waits
for the card to stop signalling busy, but a card not yet in SPI mode
drives nothing and its data line reads zeros on this board, so that wait
ran out its timeout, and the core's single reset does not always take on
the device's card. The card is non-removable, since the system runs from it,
so the MMC core does not poll it.
The DMA provider's probe establishes a documented reset-equivalent HSDMA
state: it disconnects every trigger, stops all four channels, clears their
trigger and terminal-count latches, turns IDMA off, and gives the DMA
channels no interrupt priority. The kernel includes FAT/VFAT and mounts the first
partition at `/mnt/sd` with synchronous writes. Under `wr.selftest` early
userspace leaves `linux.ok` there as a persistent, serial-port-free boot
report.

The kernel's `memset`, `memcpy` and `memmove` (`arch/c33/lib/string.S`) run
from A0 RAM too. Loads and stores share the SDRAM controller's one data row,
so a copy that alternates them opens a row for every access, which the
device measured at 6.6 cycles a byte. The aligned copy moves eight words at
a time instead, eight loads then eight stores, which the device measured at
4.0; the loop is longer than the fetch queue, hence A0 RAM, and every short
call gains from not fetching its code from SDRAM. A 512-byte copy to user space takes about 2,500 cycles in
wremu against 3,700; a raw 4 MB card read 4.98 s against 5.17 in wremu, and
5.29 s against 5.36 on the device.

The PE divides in software. Together, libgcc's `__udivsi3` and the generic
`__div64_32` behind `do_div()` took 4.4% of boot from SDRAM. Moving the
shift-and-subtract loops to A0 RAM cut that to 2.3%. The current
`arch/c33/lib/div.S` finds the top quotient bit by binary search, then
generates four bits per pass. Remainders by powers of two take a mask.
The scheduler also uses the 64-bit routine, which can skip the carry test
for small divisors. The MMU kernel links these routines in kernel text.

To check `div.S` in userspace, build the same instructions for the C33
Linux ELF ABI with separate names. Run from the repository root in
`wr-linux`. The two headers replace just the kernel's linkage directives.

```sh
D=kv260/build/div-test
B=~/wr-linux/toolchain-mmu/install/bin/c33mmu-linux-musl
mkdir -p "$D/linux"
echo '#define EXPORT_SYMBOL(name) .globl name' > "$D/linux/export.h"
printf '%s\n' '#define SYM_FUNC_START(name) name:' '#define SYM_FUNC_END(name)' > "$D/linux/linkage.h"
"$B-gcc" -I"$D" -Wa,--noexecstack -D__udivsi3=kernel_div -D__umodsi3=kernel_mod \
    -D__div64_32=kernel_div64 -c linux/overlay/arch/c33/lib/div.S -o "$D/div.o"
"$B-gcc" -O2 linux/div-test.c "$D/div.o" -o "$D/check"
```

Those commands test the PE loops. To check the KV260 kernel's
`__div64_32`, enable its hardware divides and link the word helpers
from the extended compiler's libgcc.

```sh
"$B-gcc" -I"$D" -Wa,--noexecstack -DCONFIG_C33_MMU \
    -D__div64_32=kernel_div64 -c linux/overlay/arch/c33/lib/div.S -o "$D/div.o"
"$B-gcc" -O2 -Dkernel_div=__udivsi3 -Dkernel_mod=__umodsi3 \
    linux/div-test.c "$D/div.o" -o "$D/check"
```

On the host, `python3 kv260/tools/guest-run.py --install
kv260/build/div-test/check:/div-test /div-test` checks 174,672 inputs
and prints `DIV PASS`. To compare with a kernel build, extract both
`$D/div.o` and `$KBUILD_OUTPUT/arch/c33/lib/div.o` with
`"$B-objcopy" -j .iram.text -O binary INPUT OUTPUT` and run `cmp` on the
two outputs.

With
`CONFIG_C33_IRAM_BENCH`, off by default, `echo 1 >
/sys/module/iram_bench/parameters/run` times the same loops from SDRAM and
from A0 RAM and logs cycles per unit, to check wremu's model of both against
the device. It needs about 700 bytes of A0 RAM free,
which the hot lists below leave only when they are emptied. On the device, arithmetic takes 3.59 cycles an
instruction from SDRAM and 1.31 from A0 RAM, and wremu is within 10% on most
cases, but it makes back-to-back stores from A0 RAM 16% too cheap, streamed
loads from SDRAM 13% too cheap, and short branchy loops such as division up
to 37% too dear. Likewise `echo 1 > /sys/devices/platform/s1c33-sd/read_timing`
starts per-phase counters for card reads, and reading it gives cycles a
block for the tokens, the transfers' setup, the preparation of the next
block's, the check, the wait, the status call, the CRC bytes and the rest
of each request, and for streamed reads the transfers, gap bytes, errors,
the requests that carried on and what they found in hand, with commands
and writes; `s1c33_sd.timing=1` on the command line starts them at boot,
and `check` prints them, then runs a timed read. With `printk.time=1` on
the `init.ini` line `check`'s kernel log is a boot timeline, which
`wr-console` ends with the uptime at which its prompt came up; with
`bootlog.on` on the card Grifo appends each application's load to
`bootlog.txt`, with its reads and how long opening the file, building the
cluster map, reading the sections and zeroing took. wremu's DMA model
(`dma_async`) is checked against them: on the kernel the device last ran
`check` with, a raw 4 MB read takes 2.92 s in wremu as on the device, and
with the counters on its driver total is 13,400 cycles a block against the
device's 13,700 less its writes.

A0 RAM is the on-chip RAM the CPU reaches without the bus and without
waiting (`arch/c33/include/asm/iram.h`). In wremu about 70% of every
workload's cycles wait on SDRAM: an instruction fetch costs about 1.7
cycles more than from A0 RAM, a data access 8 or 9. Grifo keeps the bottom
3 KB and the top 64 bytes of A0 RAM's 8 KB; the kernel puts its hottest data
in the rest (0x0c00-0x1fbb) and, by setting the LCD controller's IRAM bit,
takes the controller's 12 KB of IVRAM in as more A0 RAM at 0x2000-0x4fff,
for its hottest code. The panel is scanned from SDRAM anyway; the SD
driver's all-ones moved to DST RAM, the 2 KB the DMA can read. `head.S`
moves Grifo's picture out of IVRAM, where the display driver takes it over,
switches IVRAM in and copies the two sections into place before any C runs;
returning to Grifo switches it back and restores Grifo's scan registers.
`linux/a0-hot.py` chooses the sections, an exact knapsack over what each
would save per byte in wremu profiles of the boot, a shell session and the
X test, from the link map (`CONFIG_VMLINUX_MAP`) and wremu's PC and data
profiles (`WREMU_DATAPROF`); it says how to make them. The lists,
`arch/c33/kernel/a0-text.lds` and `a0-data.lds`, hold about 11 KB of
functions (the scheduler's accounting, timekeeping, slab, path walking, the
SD driver's stream) and 3 KB of data (the run queue, the timekeeper,
`current`). In wremu they take 12% off the boot to the console's prompt,
6.6% off the shell session and 9% off the X test's busy time.

`boot-test` runs on macOS. It builds a temporary FLASH image and a FAT32 card
holding Grifo, `init.app`, `linux.app`, `linux.img` and a single-entry
`init.ini` that passes `loglevel=7 wr.selftest`, boots the device's own chain
at Grifo's 60 MHz, and requires the
BusyBox PID 1 startup and one-shot diagnostic suite to complete without a
kernel panic. It then injects an `echo` command into the real `hush` over UART0
and verifies its output. It separately generates panel taps for a command and
Enter key, requires UART1 serial-core and serdev to deliver evdev records, and
requires the userspace frontend to execute that command through its PTY-backed
Hush. The test also checks the final display image for console text and the
three keyboard rows. The card and emulator
display output are kept outside the checkout and removed afterward. The card
is writable only for this isolated run; after the guest exits, the
host parses its raw FAT image and requires `linux.ok` to contain the expected
status. A console claim without persisted card bytes therefore fails the test.
Set `KERNEL` and `ROOTFS` to test alternate images without replacing the
default artifacts; `KEEP_LOG` retains the full boot log at the supplied path.
The same regression requires the SD host to announce streamed HSDMA block reads, the
DMA provider its polled channels, and the emulator to report nonzero HSDMA2 transmit and HSDMA3 receive
activity. It also
checks the panel through DRM (`wr-selftest`: a `D1` buffer of the panel's
size written and read back, a mode set, the CRTC off and on), and
requires the frontend to receive the scripted panel events from
`/dev/input/event0`.

## Building with LLVM

The same image builds with LLVM alone, from
`host-tools/toolchain-c33/llvm` (clang, lld, compiler-rt, libc++, libc++abi
and libunwind), beside the GCC world and sharing its fetched sources:

```sh
linux/llvm-world.sh
```

`llvm-toolchain.sh` builds LLVM natively in the VM, one link at a time,
and installs it into `~/wr-linux/llvm/install` with LLVM's install
components. It then makes the sysroot, the kernel's UAPI headers and musl
built by clang and lld, and compiler-rt's own CMake build installs the
builtins, crtbegin and crtend, and `libclang_rt.atomic.so` (the atomics
wider than a word, linked by `-latomic`) in clang's resource directory,
with the bare-metal builtins the kernel links. The C++ runtimes build
against the installed musl sysroot. Cross builds call the compilers by
the target's names, `c33-linux-musl-clang`, `c33-linux-musl-clang++` and
`c33-linux-musl-cpp`, which select clang's target, and
`c33-unknown-linux-musl.cfg` beside clang sets the sysroot; the LLVM binary
tools are `c33-linux-musl-ar` and so on. `musl/tests.sh` builds the C and C++
regression programs. `buildroot/llvm.fragment` selects the clang toolchain
(`BR2_TOOLCHAIN_EXTERNAL_CLANG`, Buildroot patch 0010). `build.sh` builds
the kernel with `make LLVM=` when `WR_LLVM` is set. The results go to
`linux/artifacts/llvm`:

    KERNEL=linux/artifacts/llvm/linux.app ROOTFS=linux/artifacts/llvm/linux.img linux/boot-test.sh
    python3 linux/app-test.py --kernel linux/artifacts/llvm/linux.app \
        --rootfs linux/artifacts/llvm/linux.img --artifacts linux/artifacts/llvm

Buildroot copies the versioned C++ libraries from the sysroot into the
image. The C++ regression in `app-test.py` exercises exceptions, RTTI,
constructors, threads, and unwinding through shared libraries. TinyCC and
PCC on the image link compiler-rt's builtins and `clang_rt.crtbegin.o`
under their own names
(`C33_COMPILER_RT`, set by their packages on a clang toolchain).

Where clang and lld differ from GCC and binutils here, and the change for each:

- clang reads a configuration file named after the normalized triple
  (`c33-unknown-linux-musl.cfg`), not after the prefix of its name.
- Buildroot's toolchain wrapper passes linker options (`-pie`, the
  `-Wl,-z` hardening options) to links only (Buildroot patch 0009): clang
  reports them as unused in a compile, an error under configure's `-Werror`
  probes. clang's C33 link reads `-pie` and leaves the link unchanged, an
  FDPIC program being position-independent already.
- The kernel links with `-N` under lld, which otherwise loads the ELF
  headers in a segment reaching from A0 RAM to SDRAM. Its runtime library
  comes from `$(CC) $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS)
  -print-libgcc-file-name`, because clang's target is in
  `KBUILD_CPPFLAGS`.
- clang warns about every atomic operation wider than the inline ones
  (`-Watomic-alignment`); `atomic-test` is written to make those calls and
  is built without the warning.

`llvm-toolchain.sh` alone also makes the LLVM toolchain for the C33 Linux
ELF ABI on the extended core, with compilers named
`c33mmu-linux-musl-clang` and `-clang++`:

```sh
C33_LINUX_TARGET=c33mmu-linux-musl WR_LLVM_WORK=$HOME/wr-linux/llvm-mmu \
    linux/llvm-toolchain.sh
WR_LLVM=$HOME/wr-linux/llvm-mmu/install/bin \
    WR_LINUX_BUILD=$HOME/wr-linux/linux-build-llvm-mmu \
    WR_ARTIFACTS=$PWD/linux/artifacts/llvm-mmu \
    WR_LINUX_CONFIG_FRAGMENT=$PWD/linux/kv260.config linux/build.sh
```

The extended kernel and its builtins use `c33mmu-unknown-elf` for absolute
addresses. Clang leaves the SIMD registers to userspace. The initramfs
uses `c33mmu-linux-musl-clang`, like the other programs in that system.

Without `WR_LLVM_WORK` it is installed beside the FDPIC target, in
`~/wr-linux/llvm/install`, and shares the LLVM build with it. A run removes
the sysroot of the selected target only.

## LTP POSIX tests

`make -C linux ltp-test` runs thirteen smoke cases. `make -C linux
ltp-all-test` attempts every numbered, non-speculative standalone interface
case in LTP's Open POSIX suite, then runs every successful build. Both use
unchanged upstream sources pinned to
`2279d708c817db657611a30c427c7d06c4360049` and the existing compiler,
kernel, and root filesystem. `make -C linux ltp-port-test` runs the local
regressions for bugs found during the sweep.

The sweep builds 1,294 of 1,569 candidates: 264 call `fork`, which cannot
work without an MMU, and 11 need optional features musl lacks. 1,178 pass;
each of the other 116 has its reason in
[ltp/remaining.json](ltp/remaining.json). The sweep has found signal-mask
marshalling, time64 timer-output, clock capability, large-frame compiler,
`vfork` error-path, `shm_unlink` and musl `aio_cancel` bugs, all fixed.

Every test runs through FLASH -> Grifo -> launcher -> Linux, on an isolated
virtual card. The supervisor uses genuine `vfork` followed by `exec`,
records the program's exit status, and kills its process group on timeout.
Reports retain unsupported, untested, unresolved, failure, and timeout
results separately. The main LTP harness requires `fork`; replacing it
with `vfork` would change its semantics. These are standalone POSIX trials,
not a claim that all of LTP passes on no-MMU Linux.

See [ltp/README.md](ltp/README.md) for coverage, fixes, limitations, and
reproduction commands. Artifacts and detailed reports live under
`linux/artifacts/ltp-*`. These runs use wremu with 32 MiB SDRAM; physical
hardware and the 16 MiB configuration remain separate validation.

## Expected failures

Every test that does not pass, across the suites, has one of these causes;
the suite READMEs, `ltp/remaining.json` and `gcc-test/expected/TOOL.txt`
name each case, the last every GCC result other than a pass under its
cause. GCC counts are results, several to a test:

| Cause | Where |
| --- | --- |
| No MMU: no `fork`, no page faults to report, no large contiguous blocks, no guard pages | 14 libc-test programs and 264 LTP cases built around `fork`, and GCC's `time-profiler-2`; 10 libc-test and 9 LTP memory and fault cases; libffi's over-read check; expat's 49 checks that allocate 3-7 MB in one piece; libdrm's `drmsl`, a skip-list benchmark with a 4 MB array on its stack; pixman's `cover-test`, `fence-image-self-test` and `neg-stride-test`, which check accesses with guard pages; 2 libstdc++ tests whose allocations end in `bad_alloc` |
| FDPIC | 13 GCC results: an absolute address in text from top-level `asm` (9), the address of a nested function (4) |
| musl's deliberate behaviour, the same on every architecture | 62 LTP cases (25 of them process scheduling, which returns `ENOSYS`); `strptime`, `REG_STARTEND` and `fnmatch` cases; 502 GCC results that depend on C23 and C2y names from the C library's headers (`FLT32_*`, `nullptr_t`, `ULLONG_WIDTH`, `CR_DECIMAL_DIG`), GCC's own `<float.h>`, `O_ACCMODE` without `O_PATH`, or `-fshort-wchar` to change `wchar_t`; 36 g++ and 2 libstdc++ results that depend on `NULL` being GCC's `__null` (musl defines it as `nullptr`) or a global `nullptr_t` |
| Optional POSIX features this system does not provide | 21 LTP cases: sporadic server, priority ceilings, priority-ordered read-write locks, process-contention scope |
| Configuration choices | Hush's leak-check builtin left out (9 Hush); Hush as `/bin/sh` (`wordexp` subtests); `long double` is `double` (5 libc-test math) |
| Upstream bugs | musl regex back-references (4 libc-test), BusyBox's own known `sed` and `cpio` bugs (4), 3 Hush bugs that glibc builds fail too |
| The tests themselves | 16 LTP assumptions POSIX leaves open, chiefly a page-sized `PTHREAD_STACK_MIN`; 4 placeholders; 3 undefined operations; 1 absent permission precondition; GCC's `inline5.c`, whose scan pattern does not match with a `;` comment character (xfailed on hppa for that reason); g++'s `pr120098.C` at `-O0`, whose loop bound is an uninitialized member; libstdc++'s `chi2_q_bit_flip_set`, whose hash distribution over the 30,000 samples a simulator gets measures 336.2 with musl's `rand()` sequence against a limit of 330 (2,917.8 against 3,300 over the full 300,000) |
| This machine's limits | 7 pixman tests (`pixel`, `alphamap`, `gradient-crash`, `filter-reduction`, `stress`, `composite`, and `glyph` over 5,000 iterations) take more than 20 guest minutes, about three quarters of it in software floating point (`pixel-test`, profiled); `gcc.dg/lto/pr122515` links two 160 MB arrays, past the 64 MB the data-area displacement reaches; 8 GCC and 11 libstdc++ tests run past the 240-guest-second deadline |

GCC's execute torture, binutils, the LTP port regressions, zlib, fontconfig,
libatomic and the launcher tests have no failures.

## Upstream BusyBox tests

`linux/upstream-tests/` builds BusyBox's applet and Hush suites and runs
them through Grifo on disposable virtual cards.
It preserves build errors, runtime skips, failures, timeouts and crashes,
and checks individual shell coverage after an interrupted module. See
[upstream-tests/README.md](upstream-tests/README.md) for source revisions,
reproduction commands, results and the resulting bug backlog.

## GCC and binutils test suites

`make -C linux binutils-test` runs the gas, binutils and ld suites in the
`c33-linux-musl` build tree:

| Suite | Results |
| --- | --- |
| gas | 341 passes, 10 unsupported |
| binutils | 242 passes, 18 untested, 13 unsupported |
| ld | 731 passes, 26 expected failures, 28 untested, 205 unsupported |

The expected failures are the ones upstream already expects of FRV and
Blackfin FDPIC, added for `c33-*-*linux*` by binutils' `port/0008` patch: the linker refuses
an absolute address in a read-only segment, which the loader cannot
relocate, and FDPIC makes no copy relocations or `DT_TEXTREL`.

`make -C linux gcc-test` runs GCC's execute torture (`GCC_TESTS` takes other
runtest selectors) with the installed compiler, and its programs in Linux in
wremu, booted through Grifo. The whole C testsuite gives 158,818 passes;
its 544 other results (310 FAIL, 233 UNRESOLVED and 1 XPASS) are in
`gcc-test/expected/gcc.txt` by cause, 8 tests among them that run past
the 240-guest-second deadline and passed with a 20- or 30-minute one in
an earlier run. `check-expected.py SUM` compares a run with its list and
fails on a result the list does not have. The per-target
expectations, in GCC's `port/0011` patch, are those upstream gives other
ports: no MMU (a null store does not fault, `mprotect` makes no guard
page, objects of several megabytes do not fit), FDPIC is always PIC,
anonymous arguments are passed on the stack, strict alignment, and musl
has no `_FORTIFY_SOURCE` functions and its libm reports errors by
exception, not `errno`. `run.py --tool=g++` runs `g++.dg`, its torture
and `g++.old-deja` at C++17: 56,963 passes and 37 failing results, the
36 `NULL` ones and `pr120098.C`. `run.py --tool=libatomic` gives 44 passes
and no failures. `run.py --tool=libstdc++` runs libstdc++'s suite from its
build tree: a full run gave 17,483 passes, and with the tests that did not
pass rerun on the 256 KB board below, 16 results other than a pass remain,
in `expected/libstdc++.txt`.

The C++ suite found three port bugs, all fixed: no multiple-inheritance
thunks, so a variadic virtual function reached through a second base did
not compile; a function's constant pool and exception table outside its
COMDAT group, so a discarded duplicate left words naming discarded code
(GCC's configure probe for exception-table collection links an absolute
address in `.text`, an error in an FDPIC link; its answer is preset for C33,
and upstream presets it for hppa); and a compiler rebuilt without its libgcc
split linked a private unwinder that `pthread_exit` cannot mix with.

`gcc-test/c33-linux.exp` is the DejaGnu board. It compiles and links as the
system does, and looks each program's result up by the SHA-256 of the
binary; one with none is queued and reported unresolved. `gcc-test/run.py`
alternates a DejaGnu pass in the VM with batches of up to 3,000 queued
programs on one card, which `gcc-test/runner.c` runs one by one, each with
stdin from `/dev/null`, a deadline (`C33L_TIMEOUT`, 240 guest seconds by
default) and the page cache dropped first, until a pass queues nothing
(`C33L_PASSES` stops sooner). The card's `linux.img` is a copy with the
toolchain's runtime libraries written into `/lib`, the ones the programs
were linked with. Files a program writes under its build directory, such
as coverage data, come back to the VM. Each program runs in a new
`/gcc-work` holding the input files its test lists (libstdc++'s
`dg-additional-files`, and the file its file I/O probe names after the
process), and the regular files it leaves there come back to the test's
directory, where `file-io-diff` compares them. A program that takes the
machine down is recorded as having crashed it, and the batch goes on
without it. A rebuilt toolchain reruns only the programs whose bytes
changed. Tests are told 512 KB of stack and get 1 MB: `-O0` copies a
by-value argument of half what a test is told. musl gives every thread a
stack that size too, one contiguous block each, so libstdc++'s tests,
whose thread tests could not start theirs, get 256 KB. Hundreds of programs
in one boot fragment memory until a megabyte in one piece is rare:
`libstdc++.so.6` then fails to load and threads fail to start, so `run.py`
runs a long batch's results other than success or a timeout again, one
a boot (`C33L_RETRY`), and keeps that result.

What the suites found, all fixed: GCC put out-of-object addresses such as a
loop's end (`tmp + 288` past a 240-byte array) in the constant pool, where
startup relocation, which goes by the segment an address lies in, left them
unrelocated; it addressed 64 MB and more past a symbol through the 26-bit
data-area displacement; a branch between a function's hot and cold
partitions took the 2-byte form, which cannot reach another section, both
from the length GCC computed and from reorg carrying a branch through a
crossing jump; a constant pool word for a field of a thread-local
variable, `tlsle(s+8)`, stopped the compiler; the FDPIC linker script
ignored `-z max-page-size`, `-Ttext-segment`, `-z separate-code` and
`--enable-linker-version`, folded `ld -r`'s startup and exit text into
`.text`, and kept two `.note.GNU-stack` sections; a byte array used as
words (`pr43987`) faulted when it landed on an odd address, so GCC now
word-aligns byte arrays; ld crashed on a
non-FDPIC input; ld's `.rofixup` sizing and relocation disagreed about
script-defined absolute symbols; a discarded `.rela.dyn` left its dynamic
tags; the Linux assembler made non-FDPIC objects by default; and
`poweroff` halted instead of returning to Grifo, since the kernel had no
power-off handler.

## Package test suites

`package-suites/build.py`, in the VM, builds the packages' own suites from
Buildroot's build trees of the image's packages, with the system's compiler
against its libraries; `package-suites/run.py` runs them through
`ltp/run.py`. zlib passes its static, shared and 64-bit-offset tests;
fontconfig its 16, once Hush's `command -v` printed an applet's path
(`buildroot/external/patches/busybox/0003`); expat 5,135 of its 5,184
checks, the 49 others allocations of 3-7 MB in one piece.
Two defaults of a no-MMU build break pixman's test programs. Their utilities enable guard pages whenever `mprotect` links,
and on no-MMU `mprotect` fails, so every guarded buffer was NULL and
`composite-traps-test` wrote over the exception vectors at address 0; they
are built without `HAVE_MPROTECT`. They are written for a growable stack, and
the toolchain links 32 KB, so they are linked with 1 MB; musl takes that size
for every thread's stack as well, so `thread-test`, whose 16 threads did not
fit as 1 MB blocks, is linked with 128 KB. `alpha-loop` stops itself as an
infinite loop after 10 seconds, which one composite takes longer than here;
it is built with 120. Of its 28 cases, 16 tests pass, 9 fuzzers give a
native build's checksums over their first 5,000 iterations (`glyph-test`
1,000), and the 3 that check guard pages skip. libdrm's tests build with
Buildroot's options: `drmdevice` and `hash` pass, and `drmsl` needs a
stack larger than the largest block, 4 MB. The X server's unit tests build
in a copy of Buildroot's built tree, configured again as its `config.status`
records but with them enabled: all 22 groups pass, among them input, touch,
XKB and the XI and XI2 protocol tests (its script tests need a running
server and stay out).

## What comes next

Richer keyboard modes, console session management, and power management can
grow around the proven LCD, touch, PTY, storage, and recovery userspace
paths, and an fbcon on the framebuffer would inherit the keyboard devices the
frontend now publishes.
