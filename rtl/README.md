# C33 PE soft core

`c33_core.sv` implements the Epson C33 PE integer CPU used by the WikiReader's
S1C33E07. It's a multicycle SystemVerilog design with 16 general-purpose
registers and a single memory port. The decoder is generated from the
emulator's checked-in C33 operand forms and PE validity table.

The core handles integer arithmetic, shifts, rotates, multiplication,
byte/halfword/word loads and stores, stack instructions, delayed branches,
`ext` prefixes, maskable interrupts, NMI, software traps, and `brk`/`retd`.
`ld.c`, `ld.cf`, and `do.c` raise the `fault` output and stop execution
because this core doesn't have a coprocessor interface. An ordinary
`ld.w %rd,%pc` outside a delay slot also stops, following the emulator's
treatment of that silicon-dependent read.

The core clocks each instruction through fetch, execute, and any required
bus transactions. It registers the decoded operation and operand form with
the instruction word. The core selects the fetch address during the interrupt
check and issues the bus request once arbitration permits it. If the board
already has the next sequential word buffered, the core can latch it while
retiring the current word and still check interrupts before executing it.
`mem_peek` presents `mem_peek_addr` independently of the demand bus, so
ordinary loads and stores can retire alongside a lookup. The wrapper returns
a halfword on `mem_peek_data` with `mem_peek_ready` asserted. The wrapper
suppresses a hit if the current store could invalidate that halfword. Wrappers
without a side-effect-free lookup tie `mem_peek_ready` low.
`mem_peek_advance` lets a wrapper start another read after returning the
buffered word. Retiring an ordinary load or store requires the demand bus
to acknowledge the access first.

The experimental `PIPELINED` mode queues a decoded instruction and reads
its operands while the preceding instruction retires. It forwards both
the normal register result and any postincrement update. The mode discards
queued words on redirects and memory writes. Instruction prefixes still
execute and retire as individual words.

## Build and verify

The differential test uses Python 3, a host C compiler, and Icarus Verilog.
The generic synthesis check uses Yosys.

```sh
make -C rtl test
make -C rtl synth
```

The CPU-only test starts from the reset vector in a small RAM fixture.
It compares the PC, registers, status, sleep state, and every memory write
against the repository's C33 emulator core. The fixture exercises the same
program with immediate bus responses and with wait states. It includes
interrupts between prefixes and across a delay slot, exception stack frames,
and waking from `halt`.

With `c33-epson-elf-gcc` and `c33-epson-elf-objcopy` on your PATH,
`make -C rtl test-compiled` also compiles and runs a freestanding C
checksum program. Use `CROSS_COMPILE` to specify the toolchain prefix
when it's installed elsewhere.

The synthesis top is `c33_core`. For another synthesis tool, run
`make -C rtl build/c33_decode.svh` and add `rtl/build` to the include path.

`make -C rtl primer-perf` runs six loops from the same `ubench.S` used to
measure the original hardware. It reports steady-state cycles per pass for
code in internal video RAM and external RAM, and derives relative speed from
the CPU clocks. Both cases put the load and store operands in external RAM.
`PRIMER_PERF_MHZ=60` changes the modeled FPGA CPU clock for an experiment.
The test uses a modeled DDR3 application port and doesn't check FPGA timing
or measure stock UI latency.

## Boot the original firmware in simulation

`make -C rtl system-sim` uses Verilator, a host C/C++ toolchain, and the
emulator's SDL2 development dependency. It builds `rtl/build/wremu-rtl`.
The Verilated C33 drives the memory bus and LCD register block. The existing
WikiReader emulator provides RAM, flash, SD, timers, and touch. Startup
models the Epson mask ROM's boot handoff, then executes the supplied MBR,
menu, file loader, Grifo, and card software.

```sh
make -C rtl test-stock FLASH=/path/to/flash.rom CARD=/path/to/card.img
make -C rtl test-stock FLASH=/path/to/flash.rom CARD=/path/to/card.img KEYS=apple
```

The stock test runs the same images through both CPU implementations and
compares their final 240×208 framebuffers, including the pixels generated
by the HDL display controller. It keeps guest writes in memory
and writes logs and screenshots under `rtl/build/stock`. An original V7
flash dump and a captured card reached the keyboard. The frames matched
both at boot and after typing `apple`. For the live SDL2 panel, run
`rtl/build/wremu-rtl -g -V -e /path/to/flash.rom -c /path/to/card.img`.

## FPGA board

The [Tang Primer 20K Dock target](boards/tang_primer_20k/README.md) drives a
4.3-inch RGB panel. Its C33 display test writes the same LCD controller
addresses and 1-bit framebuffer format as Grifo. A separate stock-loader
build adds a reset ROM, the original SPI flash contents, the microSD socket,
and USB serial. The board-level test sees the stock splash on the RGB pins
and follows the original loader through the first kernel instruction with a
simulated DDR3 application port. The full board simulation also matches the
reference search keyboard and the result of typing `apple`. The DDR3 build
translates a GT911 I²C touch panel on Dock J4 into the firmware's touch UART
protocol. The onboard DDR3 requires the Gowin toolchain.

The 4 KiB cached build with decode after fetch passed the Dock's CPU and
DDR3 application clock constraints in Gowin. The
[performance handoff](boards/tang_primer_20k/README.md#performance-handoff)
records the workload timings, reproduction commands, and the routing limits
of the SD DMA and early RAM prototypes. Physical boot and touch still need
bench verification. The
[Adafruit #1591 carrier](../Circuits/primer20k-adafruit1591/README.md) reuses
the same Primer module and its DDR3 and microSD connections. It has a separate
display connector and a TSC2007 resistive touch controller. Its project notes
describe the changes needed for a carrier-specific bitstream.

## Connect memory and interrupts

- Assert active-high `reset` for a rising clock edge. The first transaction
  after reset reads vector zero from `RESET_TTBR` (default `0x00c00000`),
  whose low ten address bits are cleared. The word at that address supplies
  the initial PC.
- Sample a transfer on a rising edge when both `mem_valid` and `mem_ready`
  are high. The core holds the request stable while it waits. `mem_addr`
  is a byte address and `mem_size` is 0 for a byte, 1 for a halfword, or
  2 for a word. Read and write values are right-justified, with little-endian
  byte order. Only the low byte or halfword matters for a narrow transfer.
  `mem_fetch` selects instruction halfword reads and can be high while
  `mem_valid` is low. `mem_data_access` indicates a data transaction in
  progress, including stack and exception accesses. The reset vector uses
  the same port.
- The optional `mem_early_*` outputs preview an aligned load or store on
  the cycle before its registered bus request. The core suppresses the
  preview on exception entry. The Primer experiment uses it for internal
  RAM when the bus is idle and owned by the CPU. The regular request and
  acknowledgement still complete the instruction.
- Hold `irq_valid`, `irq_vector`, and `irq_level` stable until the core
  pulses `irq_ack` or the interrupt controller withdraws the request.
  A maskable interrupt requires `PSR.IE` and a priority greater than
  `PSR.IL`. Drive `nmi` with a synchronous rising edge after software
  initializes SP. The core defers interrupt entry across prefixes and delay
  slots. A pending interrupt or `wake` can clear `sleeping`.
- `retire_valid` pulses with `retire_pc` and `retire_insn` for each
  completed instruction word, including prefix words and words that take
  synchronous exceptions. External interrupt entry doesn't emit a
  retirement.
