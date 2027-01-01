# NuttX on the WikiReader

`nuttx.app` is a launcher application, like `zim.app` and `doom.app`: the icon
menu starts it. What runs then is Apache NuttX on the S1C33E07, with the
240x208 panel as a scrolling terminal, the touch panel as a keyboard, `vi`, and
a native TinyCC that compiles C33 code on the device — including itself. NSH's
`poweroff` turns the device off and `reboot` restarts it. There is no way back
to the menu without restarting.

On the OneChipBook-12 (board revision 14) the board registers the laptop
keyboard as `/dev/kbd0` through the keyboard upper half
(`wikireader_keyboard.c`), and the terminal covers the whole panel, 23
rows, and reads key events from it in place of the touch keyboard.

It is the odd one out among the applications here. The other two are Grifo
programs: they call the kernel for files, the display and events, and they
leave the machine to it. NuttX takes the machine over instead — its own trap
table, its own interrupt controller state, its own scheduler — and keeps it
until the device stops. Grifo stays resident below `0x10040000`, untouched,
which is the only reason `poweroff` and `reboot` can work at all: cutting the
power rail and arming the reset watchdog are board specifics it already
implements, and NuttX asks it rather than repeating them.

The card is NuttX's too. It reads the slot with its own SPI and MMC/SD
drivers rather than asking Grifo, and mounts the boot partition at `/sd`, so
work saved from `vi` or built with `tcc` outlives the session. See "The card"
below.

## What you get at the prompt

NSH's own built-ins, which is most of a shell already: `ls cat cp mv rm mkdir
rmdir df du free ps top mount echo test expr printf hexdump xd sleep usleep
time uname date kill pidof pkill source exec set unset export env basename
dirname pwd cmp truncate uptime watch dmesg`, plus `if`/`while`, pipes,
redirection, command substitution, background, aliases, shell variables
(`CONFIG_NSH_VARS`) and command history.

On top of those:

| | |
| --- | --- |
| `vi` | full-screen editing on the panel — see the board README |
| `tcc` | compiles C33 code on the device, itself included |
| `hexed` | hex editor |
| `stty` | terminal settings |
| `cpuload` | per-task CPU share, sampled from the scheduler tick |
| `sz` / `rz` | ZMODEM over UART0 — the only way files leave this device |
| `mb` `mh` `mw` | peek and poke memory by byte, halfword and word |
| `lua` | Lua 5.5 with its standard library, 32-bit numbers |
| `bas` | Michael Haardt's Bas 2.4 — line numbers, `run`, `list`, the lot |
| `micropython` | MicroPython 1.29 — REPL, big integers, `os` `time` `struct` `array` over NuttX's filesystem |
| `coremark` `dhrystone` `whetstone` | the standard CPU benchmarks — see "Benchmarks" below |
| `ramspeed` `sdbench` | memory and card throughput |
| `bench` | runs all of those and writes the results to the card |
| `wrforth` | the Forth this device shipped with — see "The Forth" below |
| Toybox | 139 commands under their own names: `awk grep sed find sort wc head tail xargs cut tr uniq od xxd diff tar gzip seq stat md5sum dd tee more patch readelf` ... |

`mb`/`mh`/`mw` are worth knowing about on this board: `mw 0x00300660` reads a
hardware register from the shell, which beats rebuilding to find out what one
holds.

`sz`/`rz` transfer on `/dev/console` and land files in `/tmp`, which is the
way off the device for anything that should not go through the card.

`nuttx.app` is 2,775,212 bytes, against 1,561,040 before any of this: 76 KB
for the tools above, 38 KB for the card, 567 KB for the four interpreters,
46 KB for the benchmarks and the probe loops the model is fitted against,
the rest for Toybox.

### Lua

`CONFIG_INTERPRETERS_LUA`, which wanted nothing that was not already here:
`ARCH_SETJMP_H`, `SYSTEM_SYSTEM` and `LIBC_LOCALE` all went in for Toybox, and
`LIBM` and `SYSTEM_READLINE` were already on, so the REPL has line editing.

Two things had to be fixed to make it more than a banner. `nuttx_linit.c`
registered `luaopen_base` and nothing else, so `math`, `string`, `table`, `io`
and `os` were all nil in an interpreter that started, printed its version and
evaluated arithmetic perfectly well — while its Makefile compiled every one of
those openers under the same option and the linker then dropped them for want
of a reference. And that Makefile tested `CONFIG_INTERPRETERS_LUA_32BITS`
where the Kconfig defines `..._32BIT`, so the 32-bit number model the option
defaults to had never once taken effect. Both are in `patches/apps.patch`.

32-bit is worth having here. Measured on the device with `time`:

| | integers | floats |
| --- | --- | --- |
| 32-bit integers and floats | 0.98 s | 1.15 s |
| 64-bit integers and doubles | 2.14 s | 3.24 s |

for a hundred thousand `s = s + i % 7` and fifty thousand `s = s + 1.0 / i`.
There is no floating-point unit either way, so the second row is paying for
software doubles and 64-bit loop counters. The cost is `math.maxinteger` of
2³¹-1 and seven digits of precision.

One thing to know: `2^10 == 1024` is **false**. NuttX's own libm computes
`powf` as `expf(e * logf(b))`, which lands about two units in the last place
away from an exact power; `print(2^10)` rounds to `1024.0` and hides it.
`math.sqrt` is exact.

### MicroPython

`CONFIG_INTERPRETERS_MICROPYTHON` downloads v1.29.0 the way Lua and Toybox
are downloaded. The port is `apps/interpreters/micropython`: a
`mpconfigport.h`, a `mphalport.c` of about a hundred lines, and a `main` that
starts the interpreter and hands it a heap.

Four choices in that configuration are the port:

* **setjmp for everything the compiler would otherwise do in assembly.**
  `MICROPY_NLR_SETJMP` for the non-local return an exception unwinds through,
  and `MICROPY_GCREGS_SETJMP` so the collector finds references sitting in
  registers — MicroPython has hand-written versions of both for the
  architectures it knows, and the C33 is not one of them. The native code
  emitter is off for the same reason; the bytecode virtual machine is the
  point here anyway.
* **Single-precision floats and arbitrary-precision integers.** There is no
  floating-point unit, so a double is twice the software for no more truth.
  Integers are the other way round: without `MICROPY_LONGINT_IMPL_MPZ`,
  `2**30` overflows, which is not the Python anyone means.
* **The heap comes from NuttX and goes back.** 256 KB (`HEAPSIZE`) taken with
  `malloc` when the interpreter starts and freed when it leaves, so an
  interpreter nobody runs costs nothing but its text — the same bargain the
  Forth's workspace makes.
* **NuttX's filesystem, mounted where MicroPython keeps its own.** The
  interpreter normally owns its filesystems; here `VfsPosix` is mounted at
  the root, so `open`, `os.listdir`, `os.stat` and `import` all end at a
  NuttX descriptor and a path means what it means at the shell prompt.
  `micropython /sd/thing.py` runs a script off the card.

`nuttx.app` grows 212 KB for all of this, which buys the language whole:
classes, closures, generators, comprehensions, exceptions and tracebacks,
`sys` `os` `time` `math` `gc` `io` `struct` `array` `collections`
`micropython` `uctypes`, and a REPL with history and automatic indentation.
`tools/check.py` on the card exercises the lot; `make test` runs it.

Two things cost real time. The first is that MicroPython interns every string
its sources mention into a table generated by preprocessing those sources
with the target compiler — so the table has to be built with NuttX's own
flags, and it has to be rebuilt whenever the configuration or the source list
changes. It was generated once, in the one-time `context` step, and a stale
table announces itself as a hundred undeclared `MP_QSTR_` constants; it is a
prerequisite of the objects now.

The second is that this is a flat build with one symbol namespace, and NuttX
has a `readline()` of its own. The linker quietly gave MicroPython's line
editor the shell's, which takes a buffer and a length where the caller passed
a string object and a prompt. The interpreter started, printed its banner and
its help line, and then emitted erase-line escapes forever with no prompt —
everything else about it working. `mpconfigport.h` renames the five
`readline` symbols; `test_micropython.py` types an expression at the REPL and
insists on seeing the answer.

### BASIC

`CONFIG_INTERPRETERS_BAS`: nuttx-apps carries all of Bas 2.4 in the tree, so
there is nothing to download, and it wanted nothing this board did not
already have. Its Kconfig does name `ARCH_HAVE_FORK`, but only on the option
that shells out to a command; the interpreter itself never forks, which
matters on an architecture that has no fork at all.

```
nsh> bas
bas 2.4
> 10 for i=1 to 3
> 20 print i; " squared is "; i*i
> 30 next i
> run
 1  squared is  1
 2  squared is  4
 3  squared is  9
> bye
```

`bas <file>` runs a program instead. `test_bas.py` does that from a card and
compares every line it prints, because the failure worth catching is a wrong
number rather than a crash: this is the first thing here to lean on the
software floating point from a language where a bare number is a float.

### The Forth

```
nsh> wrforth

moko forth interpreter for S1C33 (build:23)
 Ok
include /sd/cli.4th
ls
```

This is not a new Forth: it is the one the WikiReader shipped with, the
Openmoko eForth in `samo-lib/forth`, running as a task. The `.4th` files on a
stock card are its programs, and they are *source* — `calc.4mu` is three lines
that say `include calc.4th` and then run `calculator` — so making them work
meant making the interpreter read the card, not porting each one.

Everything it knows about the world outside its dictionary goes through 57 C
calls, which is small enough to answer twice. `apps/interpreters/wrforth`
answers them with POSIX: `FileSystem_*` become `fopen`/`fread`/`opendir`,
`Serial_*` become the task's own standard input and output. The rest — the
buttons, the touch panel, the battery, the serial FLASH — answer as absent
rather than being removed, so a program that asks gets a defined answer and
not a link error. The LCD words need no C at all: they write to `0x00080000`,
which is where the framebuffer still is.

The interpreter is metacompiled by `gforth` at build time: `meta.fs` is
itself a Forth program. The Forth can also run `meta.fs` itself and gets the
same bytes; `samo-lib/forth/bootstrap.py` does that in the emulator, so the
bare-metal build in `samo-lib/forth` works without gforth. This build still
calls gforth directly. Three
changes let the same sources build both ways, all guarded by `NUTTX_FORTH` so
the bare-metal image is unchanged:

* the entry point. `main` sets up the machine — trap table, interrupt
  controller, drivers, and a cleared status register that would turn
  interrupts off for everyone. `forth_entry` sets up the two Forth stacks and
  starts the interpreter, and nothing else. Those stacks are still the
  interpreter's own 64 KB pair in `.bss` rather than the task's, because
  `cold` resets the return stack pointer there in any case — so only one
  Forth task can exist at a time.
* the workspace. On the metal the interpreter is the machine, so its two
  64 KB stacks, its 64 KB input buffer and the SDRAM the dictionary grows into
  may as well be part of the image. Under an operating system that is 448 KB
  of `.bss` spent whether anyone runs it or not, so `Forth_initialise()`
  allocates it instead and `BYE` gives it back — by way of `forth_leave()`,
  because nothing can free the block it is standing on. The one allocation
  keeps the old layout, so the data stack still underflows into the return
  stack rather than into somebody else's memory.
* the dictionary's labels stay local. Forth has words called `exit`, `abort`
  and `abs`, and sharing a namespace with a C library does not end well.

#### Every immediate word had lost its flag

Worth writing down, because the failure was so quiet. The metacompiler cannot
know a word is immediate until it reads the `immediate` after the closing
`;`, so it writes the dictionary header first and the flags afterwards:

```
	COLON	forth_dict "\073" semicolon flags_semicolon
	...
	END_COLON
flags_semicolon = 0
flags_semicolon = flags_semicolon + FLAG_IMMEDIATE
```

The assembler this was written against resolved that forward reference to the
finished value. A current one takes the first definition instead, so every
flags word assembles as zero and nothing in the dictionary is immediate. The
image still builds, still starts, still prints its banner, still evaluates
`1 2 + .` — and then `;` gets compiled into the definition it was meant to
close, the interpreter never leaves compile state, and from the first colon
definition onwards every line is silently swallowed. `hoist-flags.awk` gathers
the flags and emits them above the headers. It fixes the bare-metal build too,
which had the same hole.

`REGBIT` in `trailer.s` had a related problem: it used the same name for the
Forth constant and the assembler symbol, so 313 of them failed to assemble at
all once the assembler stopped allowing a label to be redefined.

### Toybox: the rest of the POSIX set

Toybox supplies 139 commands, and they work under their own names — `awk`,
`sed`, `find`, `sort`, `wc`, `xargs`, `diff`, `tar`, `gzip`, `od`, `xxd`,
`cut`, `tr`, `uniq`, `seq`, `stat`, `strings`, `md5sum`, `more`, `patch`,
`readelf` and the rest — with pipes, redirection and everything else the
shell does:

```sh
seq 5 | sort -r | head -2
find /tmp -type f -exec wc -c {} ';'
sort -n data | awk 'NR==1 {print "min:", $0}'
```

There is no standalone `find`, `sed` or `awk` in nuttx-apps; this is the only
route to them. Its `grep` also replaces the standalone NuttX one, which knows
six options against Toybox's twenty-eight; `dd` and `tee` come from Toybox for
the same reason, that having both would mean two `dd_main` symbols (see below).

Getting the plain names took a change to NSH itself, in `patches/apps.patch`.
Toybox is one binary behind one entry point; elsewhere a symlink per command
makes each reachable by name, and there is no file system here to hold those.
Nor can each be registered as a NuttX builtin, since that wants an entry-point
symbol per command and a multi-call binary by construction has one. So NSH
gains `CONFIG_NSH_MULTICALL`: a command that is neither a shell command nor a
registered builtin is retried as `toybox <command>` before being called
unknown. It costs one table lookup on a command that was going to fail anyway,
nothing can be shadowed because both other lookups come first, and redirection
is already applied to the task's descriptors by then, so pipelines work.

It cost more than a Kconfig flip, because the board it is documented against
is `sim`, built on a Linux host — so everything the host quietly supplies had
to be found and dealt with:

* `<sys/syscall.h>` needed `arch/c33/include/syscall.h`, and `<setjmp.h>` an
  actual implementation; both are below.
* `<paths.h>` does not exist here. Upstream already defines the one macro
  toybox uses from it for NuttX but left the `#include` (patch `0024`).
* **`vfork()` does not exist on this architecture**, and toybox's process
  spawning is built on it. Only 7 of NuttX's 18 architectures have it, and
  `SYSTEM_TOYBOX`'s Kconfig does not say it depends on one. Rather than write
  ~500 lines of stack-copying assembly for a board nobody has powered on,
  patch `0025` spawns instead — see "How processes start" below.
* `getdelim()` and `sysconf(_SC_ARG_MAX)` were both wrong in NuttX's libc,
  and upstream has since fixed both; see "Eight bugs found on the way".

Two are deliberately off: `setsid` wants session leadership, which NuttX does
not have, and `getconf` wants POSIX limit macros NuttX does not define.

The command set is `Kconfig.commands`, which upstream keeps by hand and
describes as "curated to applets known to build on NuttX" — 112 of Toybox's
317. Adding to it is a config block per applet and then finding out; that is
where the 27 beyond the original list came from, `awk` among them, which
needed patch `0027` for two names NuttX had already taken.

**One implementation per name.** The standalone NuttX `grep`, `dd` and `tee`
apps are disabled, because this is a flat build and every `*_main` is an
ordinary global symbol:

> With both enabled the linker binds Toybox's dispatcher to the NuttX app's
> `grep_main`, which takes `(argc, argv)` while Toybox calls applets with
> none and passes arguments in `toys.optargs`. It read the argument registers
> as a pointer and went off into unmapped memory. Anything named the same in
> both does this, silently — check
> `nm staging/libapps.a | grep ' T .*_main' | sort | uniq -d` after a *clean*
> build when adding an app whose name Toybox also uses; stale archive members
> give false positives.

Building it needs the network once (a pinned tarball) and GNU patch;
`make nuttx` finds `gpatch` if Homebrew has it and falls back to Apple's,
which applies this series fine. Note that toybox's Makefile only defines
`clean` when it is enabled, so a tree that has had it on and then off cannot
be cleaned until it is turned back on.

### How processes start

There is no `fork()` here, and none is wanted: NuttX creates a task at an
entry point, in one address space with no MMU, so nothing is copied and a
child never runs the parent's code. `task_spawn()` takes a *function
pointer*, and the descriptors a Unix program would set up for itself between
`fork()` and `exec()` travel with the spawn instead, as
`posix_spawn_file_actions`. NSH uses exactly this for its own pipes and
redirections.

Patch `0025` rewrites toybox's `xpopen_setup()` that way, plus the three
commands that reach for `vfork()` directly (`time`, `xargs`, and `setsid`,
which is simply off). A toybox applet is not a NuttX builtin of its own —
they all live behind the single `toybox` one — so the spawn prepends that
where needed, and anything else is looked up in NuttX's builtin table, which
is what keeps `find -exec nsh` working.

`xargs`, `find -exec` and `time` are all verified to spawn and wait
correctly, as are pipelines — which needed the state fix below, since both
halves of a pipeline are Toybox commands running at once. What is lost is `xpopen_setup()`'s callback, whose only user is
`timeout`'s `setpgid()`: the child is no longer this process, so there is
nowhere to run it. `timeout` still works; its child stays in this process
group. `find -execdir` is rejected rather than silently wrong, because it
needs `fchdir()`, which NuttX implements by asking a descriptor for its path
— something no filesystem here answers.

### Diagnostics

Mostly unavailable, and for the same kind of reason. Of the five, only
`cpuload` needs nothing from the architecture. `taskset` wants SMP, which is
one core here; `stackmonitor` wants `ARCH_HAVE_STACKCHECK` and stack
coloration; `dumpstack` wants `up_backtrace()`; `critmon` wants
`up_perf_gettime()`. None of those exist for C33.

### Toybox state is per task

Toybox keeps everything a command needs in globals — `toys`, `this`, and the
two scratch buffers — which is exactly right when every command is its own
process. This is a flat build: one address space, and a "process" is a task
sharing it with every other. Two commands alive at once wrote over each
other, which is not a corner case at all. It is both halves of a pipeline,
and it is `find -exec` or `xargs` running a command while the parent walks
its tree. It also failed quietly rather than loudly:

```
seq 3 | tac                       faulted on a half-overwritten list
find dir -type f -exec wc -c {} ; counted the first file, then printed
                                  bare names for the other two
```

Patch `0026` moves them into per-task storage, allocated on first use
(`CONFIG_TLS_TASK_NELEM`). They stay ordinary struct members rather than
becoming pointers, so `sizeof(toybuf)` and `&this` are unchanged, and the
names are the same, so the commands are unchanged too. The cost is a function
call and a TLS lookup per access, and about 9 KB per task that runs a command.

Memory is per task for the same reason. Toybox leaves blocks allocated at exit
for the operating system to reclaim, and a flat NuttX build has one heap that
outlives every task, so each command left 13 KB or more behind.
`compat_nuttx.h` maps `malloc()`, `free()`, `_exit()` and the related calls to
`lib/nuttx_task.c`, which records each block in a table in the per-task storage
and frees the remaining ones at exit. A command killed by Ctrl-C never gets
there, so the next command frees the blocks of every task that is gone.
`test_toybox.py` compares the heap before and after a set of commands.

### Archives and file identity

`tar` and the commands that compare files depend on details that a
process-per-command system supplies. `test_toybox.py` covers all of them, and
these changes are in the port:

* **`toys.stacktop` is set in the NuttX entry point** (patch `0028`). It is
  zero only in a child that runs the same command again, and `tar` and `cpio`
  open the archive only when it is set. A zero makes `tar cf FILE` write the
  archive to the terminal.
* **Inode number 0 means unknown** (patch `0029`). FAT leaves `st_ino` zero,
  so any two files compared equal: `diff` printed no differences and `find`
  reported a loop at the first subdirectory. tmpfs reports the address of the
  object as the inode number, which lets `tar` leave out the archive being written.
* **Pipes to a spawned command are close-on-exec** (patch `0030`). Otherwise
  `gzip` under `tar czf` inherits the write end of the pipe on its stdin and
  never reads end of file.
* **`lseek()` on a pipe fails with `ESPIPE`** (`patches/nuttx.patch`). NuttX
  reports success, and `tar` then reads the data it skipped as a header.
* **`xabspath()` walks a path with `lstat()`** (patch `0031`), because
  `readlink()` returns `ENOSYS` on FAT and tmpfs. `tar x` depends on it.
* **`tar` reads a compressed archive from a pipe** (patch `0032`). Upstream
  0.8.15 fails on Linux too when the archive is larger than one read.
* **`ENOSYS` from `chown` and `utimensat` is skipped by `tar x`** (patch
  `0033`), since FAT and tmpfs store neither here.
* **`CONFIG_SCHED_CHILD_STATUS` is on.** Without it the exit status of a child
  that ends before the `waitpid()` call is lost, and `tar czf` returned an
  error after writing a good archive.

### The C library's own tests

`apps/testing/libc` builds eight suites here, and they are worth having given
how the bugs below were found — by accident, one at a time, while porting
something else:

```sh
python3 boards/c33/s1c33e07/wikireader/tools/test_libc.py
```

`arch_libctest`, `atomic`, `fmemopen_test`, `fopencookie_test`,
`open_memstream_test`, `popen_test`, `scanftest` and `wcstombs`: 208 checks,
all passing. Each is also an ordinary command at the device's own prompt, so
a run here and a run on hardware compare the same thing.

`arch_libctest` is the interesting one: it covers `memcpy`, `memmove`,
`memset`, `memcmp` and `strlen` — this port's hand-written C33 assembly — at
eight alignments and every boundary size, against a byte-loop oracle.

It did not, however, cover the bug we had just fixed. Every one of its
character-search cases looked for `0x7e`, so `strchr` searching for a byte
with the high bit set was untested, which is exactly where the fault was.
`patches/apps.patch` adds a high-byte case to the `strchr`, `strrchr` and
`strchrnul` tests; reverting the libc fix makes it fail at every alignment
and size, which is the only way to know a regression test is worth anything.

`stdbit` wants C23's `<stdbit.h>`, which this NuttX does not have, and
`crctest` wants the CMocka framework; both stay off. `scanftest` needs a
writable scratch path — `CONFIG_TESTING_SCANFTEST_FNAME` points at `/tmp`
here rather than its default `/mnt/fs`.

### Eight bugs found on the way

Five were latent in NuttX itself -- three in the C library, which Toybox is
the first thing here to exercise that much of, and two in the FAT driver,
found by the card work below. Upstream NuttX has since fixed `getdelim()` and
`sysconf(_SC_ARG_MAX)` itself; `patches/nuttx.patch` fixes the other three.
The others are in Toybox: patch `0025`, and two in `bc` that `-funsigned-char`
fixes. Toybox is written for an unsigned `char` and passes that option in its
`configure` script, so the Makefile here passes it too.

Three of the eight are the same mistake: assuming plain `char` is unsigned. It
is signed here — `DEFAULT_SIGNED_CHAR 1` in the compiler's C33 backend,
because the chip's byte load sign-extends — and C leaves that choice to the
implementation, so a byte of `0xff` read into a `char` compares equal to `-1`
and not to `255`. Worth suspecting first when something on this target
silently returns the wrong answer. Note that only NuttX's `strchr` family is
target-specific in any real sense: it is invisible where `char` is unsigned,
as on ARM. Both bc bugs reproduce on any signed-char platform, this
development Mac included.

**`getdelim()` believed a size it had no business reading.** With
`*lineptr == NULL` there is no buffer for `*n` to describe, and callers
routinely pass an uninitialized size alongside — glibc and musl both ignore
it. NuttX took the value at face value and tried to allocate a
garbage-sized buffer, failing the call. A caller checking only for `> 0`
reads that as end of file, which is why `sort` and `sed` printed nothing at
all while `cat` and `wc` were fine: the line-reading path was returning "no
lines" every time.

**`sysconf(_SC_ARG_MAX)` was unimplemented**, falling through to `ENOSYS`
and `-1`. `xargs` sizes its batches with it and concluded every command was
too long.

**`ARG_MAX` is the POSIX minimum of 4096 here**, so even implemented,
toybox's `ARG_MAX - environ - 4096` leaves nothing. Patch `0025` floors that
at a usable value, which is a fix for any small-`ARG_MAX` platform, not just
this one.

**`bc` had two of its own**, both `char`-is-unsigned assumptions, both silent
(fixed by `-funsigned-char`). Its keyword table packs a POSIX flag into the top bit of a
`char` and the keyword's length into the rest; signed, that makes the length
mask sign-extend to about four billion, `strncmp()` never matches, and every
POSIX keyword — `scale`, `if`, `while`, `for`, `define`, `sqrt` — quietly
stopped being a keyword and lexed as an ordinary variable. That one bug
explained all of it: `scale=2` assigned a variable that happened to be called
`scale` while the interpreter's own scale stayed 0, so `1/2` answered `0`;
`bc -l` could not parse its own math library, which is written with `define`
and `return`; and `while` and `if` did nothing. The second: variable names in
its bytecode end with an `0xff` byte read back as `c != UCHAR_MAX` with `c` a
`char`, so `-1 != 255` was always true and every lookup used the wrong name.

**`strchr()`, `strrchr()` and `strchrnul()` never matched a byte over 0x7f.**
All three compared `*s == c` without converting `c` to `char` first, as C
requires. Where `char` is signed — as it is here — a byte with the high bit
set promotes to a negative `int` and never equals the positive `c` the caller
passed, so the search silently found nothing. `memchr()` beside them gets it
right, which is what the three were measured against. Found through `bc`,
which terminates the variable names in its bytecode with `0xff` and looks for
them with `strchr()`; it died on the first expression because the search
returned NULL and the pointer arithmetic after it underflowed into a
negative allocation size.

**FAT could not open a file whose name filled the 8.3 form.** Two mistakes in
one line of `fat_path2dirname()`, both from measuring a name against
`DIR_MAXFNAME`, the width of the name field in a directory entry. That field
is eleven bytes and holds no dot, but written out an eight-plus-three name is
twelve characters and wants a thirteenth byte for a terminator. So
`contrast.4th` was too long for the length test and skipped the short-name
parse entirely, and `payload.bin` passed the test but was copied into an
eleven-byte buffer with nothing to end it, leaving the parser reading the
stack. Either way the short name came out empty and the entry never matched.
Both kinds of file list perfectly and then cannot be opened, which is what a
card full of `.4th` and `.bin` files looks like. Only reachable with
`CONFIG_FAT_LFN`; the short-name-only build takes a different path.

### Two gaps closed on the way

`setjmp()` and `longjmp()` are now part of the architecture
(`arch/c33/include/setjmp.h`, `arch/c33/src/common/c33_setjmp.S`,
`CONFIG_ARCH_HAVE_SETJMP`), saving the ABI's four callee-saved registers, the
caller's stack pointer and the return address. NuttX's own `ostest` has a
`setjmp` case gated on exactly this, and it passes, including `longjmp(env, 0)`
returning 1. The TinyCC application carries a private copy predating this and
can drop it.

`arch/c33/include/syscall.h` is the empty one every architecture has to have,
because `<sys/syscall.h>` includes it unconditionally. This is a flat build
with no system call interface, so there is nothing in it.

### When it does not start

There is a serial console on UART0, and most of these devices have nothing
attached to it. So the panel says how far startup got: one black square along
the top per stage of `board_late_initialize` -- filesystems, framebuffer, card,
touch -- drawn straight into the framebuffer, since the terminal that could
print it in words is started by the thing being reported on. The framebuffer
is cleared as it is registered, so the first square you can see is the one
drawn after that, and the terminal paints over the row when it starts. A
normal boot shows them for a fraction of a second; a machine that stops during
startup leaves them on the screen to be counted.

Once the terminal is up, `dmesg` replays the startup log on the panel:
`CONFIG_RAMLOG` keeps it in memory as a second syslog channel, so it survives
having nowhere to be printed. `WikiReader: no card mounted: -22` is what a
failed card mount looks like there.

Startup does not depend on the card: the mount is allowed to fail and the
terminal comes up anyway.

## Benchmarks

`bench` is a device command that runs the benchmarks in turn and writes the
results to the card. It is not a test -- nothing passes or fails. The same
command runs under the emulator, so both columns come from the same file
written the same way, and the difference between them is what the emulator's
timing model is fitted against.

```
nsh> bench
bench: writing /sd/bench.txt
[1/7] coremark 18.3 s
[2/7] dhrystone 14.3 s
[3/7] whetstone 67.1 s
[4/7] ramspeed 17.2 s
[5/7] ubench 206.0 s
[6/7] selftest 1.1 s
[7/7] sdbench 4.7 s
bench: 7 of 7 ran, 328 s total
bench: /sd/bench.txt written, card unmounted -- safe to remove
```

`apps/system/bench` holds the iteration counts, starts each benchmark with the
console output going to the file rather than to a 39-column panel, and
unmounts the card when it has finished so that the line saying it is safe to
remove is true. A couple of minutes on the device. Then:

```sh
make -C nuttx bench                       # types "bench" at the emulator
python3 .../run_benchmarks.py --compare /Volumes/WIKIREADER/bench.txt
```

The harness reads its own results back out of the card image, so both columns
come from the same file written the same way. There is one list of commands
and it is in the device application: a benchmark run compared against a
differently-argued benchmark run is worse than no comparison at all.
`sdbench` writes a couple of megabytes to the card and reads them back, so use
a card you do not mind writing to -- and note that the emulator needs a
writable card image, which is to say without `wremu -R`.

At 60 MHz, the device and the emulator modelling it:

```
benchmark  metric                             emulator            device   ratio
coremark   iterations/sec                        27.91             28.69   0.97x
           CoreMark/MHz                           0.47              0.48   0.97x
dhrystone  Dhrystones/sec                    14,064.00         13,708.00   1.03x
           VAX MIPS                               8.00              7.80   1.03x
whetstone  KIPS (double precision)               14.90             15.00   0.99x
ramspeed   memcpy internal @ 1024 KB     5,375.33 KB/s     6,872.48 KB/s   0.78x
           memcpy system @ 1024 KB       7,641.79 KB/s     8,827.59 KB/s   0.87x
           memset internal @ 1024 KB    18,618.18 KB/s    17,066.67 KB/s   1.09x
           memset system @ 1024 KB      28,054.79 KB/s    25,283.95 KB/s   1.11x
sdbench    sequential write                120.00 KB/s       120.00 KB/s   1.00x
           sequential read + verify        269.60 KB/s       341.30 KB/s   0.79x
```

Whetstone is double precision on a chip with no floating-point unit, so
15 KIPS measures the software float library rather than the processor.
`sdbench`'s read ratio looks worse than it is: device card reads move about
20% run to run, where writes repeat to a tenth of a percent. The memcpy and
memset rows are the emulator's known weak spot, and
[the emulator's calibration notes](../emulator/README.md#calibration) say
what is behind them and why it does not reach real work.

`ubench` is not in that table because it is loops rather than a score; it
is what the memory model is actually fitted against, and it lands at 0.141
RMS log error with 29 loops within 10%. `selftest` runs a line of each of the
five languages on the image and checks the answers.

`tools/run_ubench.py` drives it in the emulator the way `run_benchmarks.py`
drives `bench` — the same card, the same grifo, through the real flash chain
— and `--compare /Volumes/WRBOOT/ubench.txt` puts the two columns side by
side. On the device: boot NuttX from the launcher, type `ubench`, wait for
it to say the card can come out. It writes `/sd/ubench.txt`.

All 79 loops in one sitting, 2026-09-15, which is what `ubench-device.txt`
now holds. The disagreement falls into three groups, and only one of them
was where it was assumed to be.

**Instruction fetch from SDRAM is right, and not the problem.** The
pure-fetch loops land within 1% — `alu sdram` 0.990, `long sdram` 0.992,
`size 16` 1.000 — and the two loops added to test the asymptote agree:
`f128` is 354.00 against 354.00 modelled and `f256` 687.00 against 702.00,
so at 270 and 526 bytes, well past any residency, a code byte costs what
the model says. `iqb_first` does not need moving. That retires the reading
the rv32 interpreter's all-SDRAM build first suggested.

**An unconditional jump was undercharged: `br32` came back at 1.612.** It
is `long` with half its adds replaced by `jp` to the very next instruction
— the same 67 instructions in the same 138 bytes — and the device charges
129 cycles more for those 32 jumps where the model charged 9. The taken
branch cost in `cycle_cost()` is reached only from the *conditional*
branches; `jp` and `jpr` took the manual's flat 3, and what the hardware
pays for restarting its fetch was not modelled. `branch_bubble` now prices
it and the loop lands at 0.981 with every other loop unchanged; the
[emulator's notes](../emulator/README.md#what-an-unconditional-jump-costs-the-fetch-path)
have the mechanism and the two shapes that were tried and rejected.

**The fetch-window family misses in both directions**, by up to 2.9x:
`bcs18o12` 2.935, `bcpad4` 2.744, `bcal4` and `bcs26o4` 2.624 where the
model says fast and the device says slow, and `bcal8` through `bcal14`,
`bcs26o8`, `bcs26o12` around 0.84 the other way. That is the known
`iq_lookahead` question — the lookahead predicts every one of these
correctly and is off because it made real code worse. It still does:
scored against the rv32 interpreter's four builds, which is a real-code
measure the decision did not have at the time, `iq_lookahead=6` takes the
RMS log error from 0.0877 to 0.0955. Two independent real-code measures
now say the same thing, so the note in `model.c` stands and the thing to
try is still a prefetch that fills only when the interface is idle.

The data-movement cluster is unchanged and still the largest single
group: `st2` 0.697, `ld2w` 0.732, `copydisp` 0.717, `mix16` 0.795 — the
model charges loops that move data 20 to 34% too much.

Three of the benchmarks in the tree are not in the set. `cachespeed` depends
on `ARCH_ICACHE` and `ARCH_DCACHE`, and the C33 has neither -- which is the
answer it would have given anyway. `cyclictest` wants a `/dev/timer`
character driver this board does not implement. `osperf` wants the
high-priority work queue, and turning that on to measure it would add a
thread to the shipping image.

Two things about the plumbing are worth knowing before changing it.
`exec_builtin()` carries all three streams in its redirection structure and
acted on two, so a builtin's standard error went to the console whatever it
was told -- which is where Dhrystone prints the variable checks that say the
run was valid. And each benchmark must be handed a *descriptor*, not a path:
opening the file per stream puts two handles on one FAT file, and whichever
closes last writes its own idea of the length into the directory entry. One
descriptor shared by `dup2` is the only arrangement that works.

## The card

```
nsh> mount
  /proc type procfs
  /sd type vfat
  /tmp type tmpfs
```

The chip has one SPI master, and both the card and the serial FLASH hang off
it behind their own chip selects on port 5. `arch/c33/src/s1c33e07_spi.c`
drives it as a NuttX SPI bus; the board file owns the parts the controller
knows nothing about -- the chip selects, and the card's supply, which comes up
as rail-off, then rail, then buffer, because raising the buffer into an
unpowered card back-feeds it. Above that are NuttX's stock `mmcsd_spi` and
`vfat`, and the MBR reader, since a WikiReader card is partitioned: a small
FAT32 boot volume and a much larger exFAT one. Each partition is registered as
`/dev/mmcsd0N` and the first is mounted.

The exFAT partition stays unreadable -- NuttX's FAT driver does not do exFAT.
`zim.app` reads it through Grifo, which does.

A block does not go a byte at a time. High-speed DMA channel 3 drains the
receive register into the buffer while channel 2 refills the transmit register
from a fixed word of ones, and because that register empties when the shifter
takes its contents rather than when it finishes with them, the next word is
already queued while the current one is on the wire. The CPU writes one word
to start it and then waits. Characters are 32 bits wide for this, which is the
whole point: 128 transfers to a sector instead of 512. Measured in the
emulator, against the same run reading the same card:

| | MCLK cycles per 512-byte block |
| --- | --- |
| CPU, a byte at a time | 29,670 |
| DMA, byte units | 36,822 |
| DMA, 32-bit units | 16,892 |

The wire itself is 16,384 of those cycles at MCLK/4, so the last row is within
3% of what the clock allows, and the middle row is why this is not simply "use
DMA": at one request per byte the engine setup costs more than the CPU loop it
replaces.

Three things about this are the board's and not the manual's, and all three
come from the Grifo driver beside it, which was measured on hardware:

* A 32-bit character arrives most significant byte first, so each word has to
  be reversed after the transfer.
* Changing the character width needs an enable cycle, and an enable cycle with
  the card selected costs it a bit of whatever it is shifting out. The clock
  pin is parked as a GPIO held at the idle level while the width changes.
* The engines write to SDRAM dependably and to the internal RAMs less so, so a
  buffer below `CONFIG_RAM_START` takes the CPU path, as do short or
  misaligned ones.

A transfer that stalls is not retried: what arrived is finished by the CPU,
and DMA stays off for the rest of the session, because an engine that stopped
early has already left the card mid-block.

The descriptor and the transmit word live in the chip's 2 KB descriptor RAM at
`0x00084000`, which is where Grifo keeps its own -- harmless, since Grifo is
not running.

`wremu` models all of this, including the SPI bit rate, the DMA engines' bus
timing and the card's block timing, so the numbers above are the emulator's
model of the device rather than host time.

## Layout

The port is about 11,000 lines spread over three upstream projects. Carrying
their trees here would add some 340 MB to every clone, so this directory holds
the port and nothing else:

```
revisions           the three upstream repositories and the exact revisions
overlay/<name>/     files that do not exist upstream -- the port itself
patches/<name>.patch  diffs against those revisions for files that do
fetch.sh            clone the revisions into work/ and lay the port over them
update-port.sh      the reverse: record work/ back into overlay/ and patches/
work/               the reconstructed, buildable trees (git-ignored)
```

`overlay/` is ordinary source: `arch/c33` (the architecture port), the board
under `boards/c33/s1c33e07/wikireader`, `libs/libc/machine/c33` (word-at-a-time
string routines in assembly) and `apps/interpreters/tinycc`. TinyCC's C33
back end, which the Linux image's compiler shares, is in the repository's
`tinycc/` (its `revision`, `patches/` and `overlay/`). `patches/` is the
small change to existing upstream files:
registering the architecture in Kconfig, NXTerm's VT100 parsing and batched
rendering, and the packed-framebuffer fixes.

The port builds against the NuttX 13.1.1 release, and the patches also carry
these changes from NuttX master, which the port's tests depend on:

| Upstream commit | Change | Test that fails without it |
|---|---|---|
| nuttx `05095b6960` | batched `pty_write()` output, with 13.1.1's fixed signal characters and master's CR/NL rule (a CR is added only before a newline the caller wrote, under `ONLCR`) | `test_scrolling`, `test_ps_output`, `test_pty_output` |
| nuttx `1ebffe4cdf` | `TIOCGWINSZ` and `TIOCSWINSZ` on serial and pseudo-terminals | `test_vi` |
| nuttx `a73ae1c472` | `getdelim()` returns a last line that has no delimiter | |
| apps `a06183157` | NSH keeps the exit status of the last command | `test_tinycc` |
| apps `412cfd8a6` | `pclose()` returns the termination status | |

On 13.1.1, `popen()` is the `system/popen` application, so the `app`
configuration enables `CONFIG_SYSTEM_POPEN`; master moved it into the C
library. `test_pty_output` compiles 13.1.1's `pty_write()`. Master's version
of the test also checks EIO after a hang-up and the `ISIG` and `c_cc`
signal settings, which 13.1.1 does not implement.

Terminal output on 13.1.1 is 14-17% slower in the emulator than on the
master revision before it (`test_scrolling` 1.83 s against 1.61 s), mostly
because master inlines the atomic operations under the semaphores. That
change is a series that does not apply to the release.

## Building

```sh
make nuttx
```

from the repository root, or `make` in this directory. The first build clones
NuttX, nuttx-apps and TinyCC into `work/` — about 340 MB and the only step that
needs a network. Everything after that is local. The result is `nuttx.app`
here, stripped, and `work/nuttx/nuttx` with its symbols kept for debugging.

Besides the C33 toolchain, the build needs GNU `make` and `flock`
(`brew install make flock`) and Python. `fetch.sh` creates a private virtual
environment in `work/nuttx/.venv` for kconfiglib and `kconfig-tweak`, so
nothing is installed system-wide.

Nothing else in the tree depends on this: `make`, `make grifo`, `make zim` and
`make doom` never reach it, and it does not need them either — it links against
none of the kernel. The dependency only runs the other way, and only at run
time: putting `nuttx.app` on a card needs Grifo and the launcher, and `make
test` skips if they have not been built.

`make clean` removes the build products and keeps the configuration, like the
other applications; `make distclean` drops the configuration too, and `make
realclean` the fetched upstream trees with it. The repository's own `make
clean` reaches only the first of those.

Besides the C33 toolchain this needs `gforth`, which metacompiles the Forth,
and a network for the pinned Toybox and Lua tarballs. Any `awk` will do; the
scripts that generate the Forth's symbol table and hoist its dictionary flags
are POSIX, and `AWK` and `GFORTH` are both overridable.

### The build is reproducible

`make repro` builds twice from clean and compares: two builds of an unchanged
tree give a byte-identical `nuttx.app`, down to the DWARF in the unstripped
kernel. That is what makes "did this change the output?" a question with an
answer, which comes up constantly when touching the compiler, the linker
script or a configuration option.

Three things had to be fixed for it. Two were clocks: NuttX's `uname` carried
`__DATE__ " " __TIME__`, which upstream has a switch for
(`CONFIG_LIBC_UNAME_DISABLE_TIMESTAMP`) and which still leaves
`CONFIG_VERSION_BUILD` to say which source the build came from; and
MicroPython's banner is upstream the output of `git describe` and the date the
build ran, which here is a tarball with no repository and a calendar, so it
says the version that was downloaded instead.

The third was the interesting one. `libapps.a` is built up one subdirectory at
a time, each contribution appended under a lock by whichever parallel job
reached it first, so the order of its members was the order this machine
happened to finish compiling them in — and the linker lays sections out in the
order it pulls members from an archive. The image differed between builds by a
few bytes of padding, with the size alternating between two values.
`apps/tools/canonicalize-archive.sh` puts the members back in sorted order once
the archive is complete. It is not a four-line script because the member names
are not unique: NuttX names an object after its source path with the
separators turned into dots, and toybox's `lib/env.c` and `toys/posix/env.c`
land on the same name, so extraction has to be done an instance at a time or
the image loses one of them.

`CONFIG` picks the board configuration; it defaults to `app`, the one this
directory exists to build. `lcd`, `tcc`, `nsh` and `ostest` are for a loader
that hands over the whole machine and never wants it back, and are documented
in `work/nuttx/boards/c33/s1c33e07/wikireader/README.md` along with their
tests.

## Putting it on a card

```sh
make grifo zim nuttx
zim/make-card-image --nuttx card.dmg archive.zim
```

That adds `nuttx.app` and `nuttx.ico` to the boot volume and a third line to
`init.ini`, after the ZIM reader and the stock reader, so the menu offers all
three. The application needs nothing else on the card.

## Changing it

Edit in `work/nuttx`, build and test there, then:

```sh
make -C nuttx update-port
```

which sorts every change into `overlay/` or `patches/` by whether the file
exists upstream, and leaves the result for review with `git diff`. `make -C
nuttx diff` shows what has not been recorded yet.

Updating to a newer upstream is the same two steps in the other order: bump
the revision in `revisions`, run `./fetch.sh --force`, fix whatever the patch
could not apply, and run `update-port.sh`.

## How the handoff works

Grifo's loader reads the ELF's section headers, places every allocated section
at its linked address, zeroes the `NOBITS` ones, and jumps to `e_entry` with
interrupts enabled. There is no special application format and nothing to link
against: `wikireader:app` only has to be an `ET_EXEC` C33 image that stays
above `0x10040000`, which `CONFIG_RAM_START` arranges.

Coming in, NuttX's `_start` clears `PSR.IE` on its first instruction, so
nothing of Grifo's runs once the jump is taken. `up_irqinitialize()` keeps a
copy of the trap table, then clears the interrupt controller and installs
NuttX's own. `c33_lowsetup()` stops the watchdog — Grifo arms a 20-second reset
before calling an application, and NuttX would never poke it.

Going out is nine instructions in `wikireader_grifo.c`: disable interrupts,
restore that trap table, and `int 1` with the halfword `16` after it, which is
Grifo's `System_exit`, with `EXIT_POWER_OFF` or `EXIT_REBOOT` in `%r6`.

Nothing else is handed back, because nothing else can matter. `System_exit`
runs to `power_off()` or the reset watchdog with interrupts disabled — Grifo
only ever restores an interrupt state it saved, never enables unconditionally —
so no interrupt can be delivered between the trap and the end, and the
interrupt controller can be left exactly as NuttX had it.

That is worth spelling out because it was not true of the first version of
this, which returned to the icon menu with `EXIT_RESTART_INIT`. Grifo reloads
the launcher off the card with interrupts on, and NuttX's timer and serial
sources were still enabled in a controller whose table no longer had handlers
for them, so it panicked. Coming back needed the enable registers saved at
startup and restored in the right order, a stack switch because the reload runs
on the caller's stack, and the frame buffer blanked because the launcher draws
over whatever is there. `poweroff` meaning power off costs none of that.

## Testing

```sh
make -C nuttx test
```

boots the emulator through Grifo from a generated card, taps the first icon,
runs `uname` and `free`, and leaves with `poweroff`; then does it again with
`reboot`. `--compile` adds compiling and running a C file on the device, which
costs about a billion emulated cycles.

It checks what the device did, not only what was asked for. wremu models the
power rail Grifo toggles and the reset its watchdog asserts, so `poweroff` has
to end the run with `stop reason: powered off` and stay down, and `reboot` has
to reset the machine and bring the launcher all the way back up. Grifo's
printed exit code — 1 and 2 — is checked too, since that is the argument
surviving the trap.

`test_sdcard.py` runs next: it builds a partitioned FAT32 card, checks that
the guest's `md5sum` of a 64 KB file matches the digest computed here, has the
guest write a file and unmount, and then reads that file back out of the raw
image rather than believing what the guest said about it. It also fails if
nothing came in over DMA or if a transfer stalled into the CPU path, so a
silent fallback shows up as a failure and not merely as a slower run.

`test_lua.py` and `test_wrforth.py` follow. The first runs `check.lua` off a
card and fails if any library is missing, which is the failure that matters
for an interpreter that starts either way. The second types a Forth session
and then `include`s `cli.4th` — this repository's own program, the one a stock
card carries — which opens directories and files, reads lines, writes, renames
and deletes, and so exercises most of the interpreter's C calls at once. It
also checks that a colon definition actually takes effect, because a Forth
whose immediate words have lost their flags passes every simpler test.

`test_toybox.py` runs `check.sh` off a card: archives by name and through
pipes in both directions, an archive made on the host and one unpacked there,
and `diff`, `find`, `du`, `cp`, `cpio`, `sha3sum`, `bc` and exit statuses.

`test_libc.py` beside it runs NuttX's own C library suites; see "The C
library's own tests" above.

The port's own tests — the 215-tap terminal regression, the compiler and
self-hosting runs, the ASan/UBSan host tests for the graphics, terminal, PTY
and touch code — live in the board's `tools/` directory and are described in
its README. They exercise the same code through a direct ELF boot or the
FLASH/card loader, and are the right place to look when something breaks that
is not the handoff itself.

## What is missing

Everything the port's own README lists, and, specific to running as an
application:

* **No exFAT.** The card's second partition, which is where a ZIM archive
  lives, is registered as `/dev/mmcsd0p2` and cannot be mounted: NuttX's FAT
  driver does FAT12/16/32 only. ChaN's FatFs would read it.
* **No card detect.** Nothing reports the slot's state, so `SPI_STATUS` says
  the card is present and a missing one shows up as an identification
  timeout at boot. Swapping cards while running is not handled at all.
* **No buttons, no power management.** The front buttons are not bound, and
  the device does not suspend. The idle loop halts, which is most of the
  benefit, but a NuttX session will flatten the batteries faster than the
  reader does. Nobody has measured the current either way.
* **No power measurement.** The emulator models the SDRAM timing, the
  watchdog and the power rail, but not the panel's electrical behaviour or
  power draw, and no meter has been put on the device.

## On hardware

It has run on a physical WikiReader since 2026-09-12 — display, touch, card
and benchmarks — started from the launcher off the boot volume, with the
handoff back through Grifo working both ways. The device's own benchmark
results are kept beside the port as `*-device.txt` and are what the
emulator's timing model is fitted against; see "Benchmarks" above.

Three bugs surfaced there that no emulator run could have found, and they
are worth knowing about before touching the same code:

* **A whole-byte write to P5's function register took SDA10 with it.**
  Configuring the card's chip select wrote all of `P5_03_CFP`; P53 carries an
  SDRAM address line, and the machine died mid-instruction with the panel
  frozen on its last contents, because the framebuffer is internal RAM and
  nothing was left running to clear it. Use `modifyreg8` on the fields you
  own.
* **MCLK is 60 MHz, not 48.** The crystal is 48 and Grifo's PLL makes 60.
  `CONFIG_S1C33E07_MCLK` said 48, which left the scheduler tick 25% fast,
  `udelay` 25% short, the SPI clock high and both serial ports unusable.
  The 48 MHz figure is right only for a loader that never starts the PLL.
* **Touch runs at 9,600 baud, not 38,400.** `CTP_BPS` is 38400 in
  `samo-lib/include/samo.h` and 9600 in `samo-lib/include/boards/samo_a1.h`,
  which is this board and wins.
