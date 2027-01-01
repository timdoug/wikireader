# C33 PE soft core

`c33_core.sv` implements the Epson C33 PE integer CPU used by the WikiReader's
S1C33E07. It's a pipelined SystemVerilog design with 16 general-purpose
registers, an instruction port, and a data port. The decoder is generated
from the emulator's checked-in C33 operand forms and PE validity table.

The core handles integer arithmetic, shifts, rotates, multiplication,
byte/halfword/word loads and stores, stack instructions, delayed branches,
`ext` prefixes, maskable interrupts, NMI, software traps, and `brk`/`retd`.
`ld.c`, `ld.cf`, and `do.c` raise the `fault` output and stop execution
because this core doesn't have a coprocessor interface. An ordinary
`ld.w %rd,%pc` outside a delay slot also stops, following the emulator's
treatment of that silicon-dependent read.

The pipeline has four stages.

- **Fetch** fills a three-entry queue from the instruction port and marks
  each word as a call or a return on the way in.
- **Decode** reads the queue head, the pending `ext` prefixes, and the
  register file, and registers the base and offset of a data address. It
  redirects fetch for unconditional PC-relative transfers, conditional
  branches predicted taken, and predicted returns.
- **Execute** commits every architectural change apart from a load result.
  ALU instructions, shifts, loads, and stores each take one execute cycle.
  A conditional branch that goes against the prediction and a transfer
  through a register redirect fetch from execute. Multiplies, bit
  operations on memory, `pushn`/`popn`, and exception entry stay in execute
  for several steps.
- **Memory** writes a load result one cycle later. Forwarding covers the
  execute result and the postincrement update. Most consumers of an
  immediately preceding load wait one cycle. A register move or
  extension only waits for its source, and a return doesn't wait
  for a general register named by fixed bits of its encoding.
  The C33ext core can overlap a dependent compare as described below.

A 16-entry return-address stack supplies the target of a `ret` while the
return address is still being loaded, and the loaded value is compared with
the prediction. On the C33ext core a predicted return can start the next
instruction as the stack read completes. If the caller changed the saved
address, the core cancels the speculative instruction and resumes at the
loaded address. A simple slot of `ret.d` runs once in either case. A more
complex slot keeps the separate return cycle.

Interrupt requests pass through one registered compare
stage before execute, so the interrupt controller sits outside the
instruction-address path.

A PE build predicts backward conditional branches taken and forward
branches untaken.

### The C33ext pipeline

The parameter `EXTENDED` selects the core: 0 is the C33 PE of the
WikiReader, the Tang Primer 20K and the OneChipBook-12, and 1 is the C33ext
core of the KV260 with every unit described here and in
[MMU.md](../kv260/MMU.md).

The C33ext core predicts exceptions to the rule for backward and forward
branches with three-bit saturating counters.
One table learns the bias of each branch PC. A second mixes the PC
with ten bits of recent branch outcomes. A chooser indexed by PC learns
which prediction to trust when the two disagree. Each predictor has
two banks of 16,384 entries, one for each halfword of a fetch.
The direction counters start at weak agreement when the FPGA is
programmed and stay warm across CPU resets and address space changes.
The prediction and counter snapshots travel through the queue.
Only a resolved conditional branch trains the tables.
Aliasing and concurrent reads of an old value can cost a redirect.
Execute still determines the outcome.

The core can request a likely target a clock before the branch reaches
decode. A 2,048-entry table with targets in block
RAM and tags in distributed RAM remembers
where decode redirected two cycles after a given PC. If decode was
empty, the lookup uses the fetch PC instead. The synchronous read
takes one cycle and the speculative instruction fetch takes another.
The page number of the target indexes the fetch micro-TLB on that early
request, so crossing a page boundary needn't force a retry. The
normal direction predictor still chooses the path in decode.

The request leaves the sequential PC intact. Decode can keep the
response only for a transfer to exactly that virtual address. A
delayed branch must already have its slot in the queue. If that
slot and a stalled branch leave room for just the target, fetch
saves its successor until the queue drains. A different target
retries through the normal miss path.
If decode wants to continue sequentially, the core discards the
response, including any fetch fault. The MMU checks the current
mapping and permissions on every request. The table holds addresses
only, so changing instructions doesn't require flushing it.

`LINUX_TEST_PROFILE` of the KV260 simulator reports speculative
requests (`early_sent`), accepted responses (`early_used`), wrong
addresses that required a retry (`early_stale`), and targets that
decode could accept early (`decode_targets`). Count resolved conditional
branches and wrong directions with `conditional` and `mispredicted`.
These include branches issued as part of a pair. A stalled branch
can hide a fetch cycle, so use elapsed clocks to measure the gain.

The core can issue a register or signed six-bit immediate `cmp` together with a conditional
branch, including its delayed form. Equality can resolve alongside the
subtract that updates all four arithmetic flags. Signed and unsigned
order tests register the operands, follow the prediction for a cycle
and check it with two parallel halfword comparisons. The branch PC
supplies the displacement base and history index. An interrupt before
the pair resumes at the compare. A register or six-bit immediate
`and` can also issue with `jreq` or `jrne`, including delayed forms.
It updates both the destination register and the logical flags. A
load feeding the mask still interlocks. Prefixes, delay slots and
fetch faults prevent pairing.

An ordinary register-indirect, postincrement or stack-relative load
or store can also issue with a non-delayed conditional branch. The
branch reads the existing flags while the memory operation uses separate
register indices. Both instructions retire together when the
access succeeds. A data fault, an alignment trap or an interrupt
before the pair saves the PC of the memory instruction. A handler that
skips just that instruction resumes at the branch.

The core can predict either direction even when the pair spans two fetches. For a
taken prediction without a delay slot, a stall holds both words
until the pair issues and redirects fetch. Otherwise the upper halfword
of the second word stays in the queue as the fall-through
instruction or delay slot. A delayed branch can pair
only when its slot has already arrived and passed the fetch and
privilege checks. Otherwise the compare issues separately so a slot
fault saves the new flags and restarts at the branch. The slot of a
paired compare and branch issues separately.

A dependent `cmp` can start while a load returns.
Either or both operands can come directly from the extended load
result. The next instruction sees the new flags, including the borrow
for `adc` and `sbc`. A paired branch follows the prediction until the
compare finishes. On a miss the core discards the wrong-path instruction
before it can commit, or keeps a delay slot and corrects the destination.
Compares in delay slots and extended register forms that change the
left operand still wait for the register write.

The two halves of a fetch have separate target adders. Decode selects
the address after it knows whether the upper half belongs to a pair.
The core also checks the sign bits of a late compare directly for
signed ordering. An immediately dependent `adc` or `sbc` waits for
the registered carry to avoid two consecutive carry chains in one
clock. This includes an arithmetic instruction in a delay slot.

A single `ext` prefix and a direct branch or
call can issue together. The branch halfword supplies the PC and
history index. The return stack skips the slot of a delayed call.
Across fetches the same stall and redirect rules apply as for a
paired test and branch. If a fault restarts the transfer, execution
resumes at the prefix.

A plain `ld.w rd,rs` followed by an integer
operation that overwrites `rd` can issue as a pair. This covers add,
subtract, AND, OR, XOR, shifts and rotates. Decode reads the source of the
move for either input that uses the result, including both inputs of
`ld.w r0,r1` followed by `add r0,r0`. The move doesn't need a separate
write port. The pair can span two fetches. A prefix, delay slot or fetch fault keeps
the instructions separate. An interrupt ahead of the pair resumes
at the move.

The core can also issue two independent instructions
with separate register destinations. The second lane handles register
moves, small constants, sign and zero extension, compares, add, subtract
and bitwise operations. It can run alongside a regular integer instruction,
a load or a store. An eligible delay slot can also execute alongside
the branch. The branch tests the old flags before the slot changes them.
Prefixes, register dependencies and unavailable operands usually
split the pair. For a left shift by up to three bits followed by a
register add, the second lane can scale either or both inputs itself.
It also uses that scaler for an independent `sll` by zero to three bits
and can do an `srl` by eight with fixed wiring. These shifts update N
and Z while preserving carry and overflow from the first lane.
After a register logical operation, `ld.ub` can take the low byte
directly from the first lane without changing its flags.

A backward `memmove` often follows `copy.w` or `copyu.w` with a
subtract from the postincrement register. The second lane can take
the updated base during the read and commit the subtraction and its
flags when the store succeeds. A subtract that also uses that base
as the subtrahend still runs separately.

The second lane cannot fault. It commits with the first, so a denied
load or store leaves both operations uncommitted. A third register
bank and forwarding paths supply the newest result to either lane.
When both operations set flags the second wins for each bit it changes.
For example, an XOR preserves the carry from a simultaneous add.
The simulator reports `dual_alu` pairs, including `dual_slots` with a
branch in the first lane. These are a subset of `paired`.

An ordinary integer instruction, load or store can also issue with a
following EXT in the same fetch or the next queued fetch. The prefix
doesn't need a register port. Decode saves its bits for the next
instruction, which can itself be another prefix. If the first instruction
faults, the prefix is discarded. If it succeeds, interrupts wait for
the prefixed instruction to finish. These pairs count toward `paired`
and don't increment `dual_alu`.

Integer multiplies retire in execute. For one cycle the output register of
the multiplier supplies ALR and AHR
directly. Then each half copies into its accumulator unless a younger
write takes priority. A halfword multiply updates only ALR. This keeps
write selection off the output path of the multiplier, and the next instruction
can still read the result immediately.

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

### The C33ext core

With `EXTENDED=1`, `c33_core` is the core of
[kv260/MMU.md](../kv260/MMU.md): user and supervisor modes, banked stack
pointers, the fault registers, `tlbi`, `fence`, `ll.w`, `sc.w`, `ll.d` and
`sc.d`. It also implements the line, pixel, division, floating-point, CRC
and vector instructions. `mul8x4` scales four bytes by
one factor with four 8-bit products in three execute cycles. It uses the
same byte multiplier as `vmuln.b` and `vmula.b`. To round the product
divided by 255, the multiplier adds 128 to the product and
the next stage adds the high byte back before taking the high byte of
the sum. `vmula.b` uses the high byte of `a * (b + 1)` directly.
`addsat.b` adds four bytes in two cycles.
`crc32.w` folds four bytes into a gzip CRC in two execute cycles. It
uses parallel XOR trees between the registers of the arithmetic unit.
`clz.w` and `ctz.w` share the priority encoder of the divider. The latter
reverses the input bits. Both return 32 on zero and take two
execute cycles.
`divremu.w` aligns the divisor by the highest set bits and tests one
quotient bit per clock. It returns the remainder in ALR.
`c33_float.sv` performs single-precision arithmetic and signed integer
conversion. Scalar instructions share SIMD lane 0, which includes a
24-bit significand multiplier and a divider that generates two bits per clock. For each digit, the divider
subtracts one, two and three times the divisor in parallel and keeps
the largest multiple that fits. After 13 digits the final remainder
supplies the sticky bit. A common rounding path handles normalized
results and a one-bit left shift directly.
`c33_double`, in the same file, performs double-precision arithmetic,
comparisons in both formats and conversions. Its multiplier sums eight
26 by 13 bit products in pipeline stages. Both words of a double now
return in one clock. Only `sc.d` borrows a second-lane integer read port.

`c33_vector.sv` holds sixteen 128-bit registers. The low 32 and 64 bits
serve as scalar registers. Moves use the short SIMD pipeline. Arithmetic
and conversions hold execute until writeback and use the load bank to
write scalar FP results. Scalar and SIMD instructions share forwarding,
dependency checks and the VE trap, including a check before a delayed
call or return can change the stack.
Integer adds, compares, shuffles and shifts take one execute stage behind
the operand registers, and multiplies are pipelined through 24 DSPs.
`c33_mmu.sv` sits between the core and the memory ports. Its 16 fetch,
64 load and 64 store entries are backed by a shared TLB and the Sv32
walker. A fault is signalled before the
access leaves the core, so every fault is precise.

```sh
make -C rtl test-mmu
```

Run it with Verilator, Icarus and the C33 LLVM tools built by
`host-tools/toolchain-c33/llvm/build.sh`. It builds
`mmu_test.S`, a self-checking program that covers each privileged
operation from user mode, fetch and data faults with each cause, faults
in delay slots and on prefetched instructions, A and D repair and retry,
stack instructions across a page end, halfwords and words at every address
of two lines and across two pages, an exception frame that straddles a
page, ASIDs, each `tlbi`, `ll.w`, `sc.w`, `ll.d` and `sc.d`, and both stages of a double
fault. The Verilated core and translation unit run it in lockstep with
the C model of the emulator, and the harness compares the registers, special
registers and stored words at every retirement, with and without random
memory stalls (`MMU_STALL_SEEDS`). `scalar_test.S` exercises all 2,816
register combinations in the unprefixed F0–FA groups and checks that the
384 vacated words raise vector 3. `vector_test.S` mixes scalar and SIMD operations,
including first use in a delay slot and narrow stack loads and stores.

Run just the C33ext calling convention check with `make -C rtl test-fp-abi`.
It links the freestanding FP caller and callee in `host-tools/toolchain-c33/tests/abi`
and runs the result under memory stalls. It exercises mixed-width argument
slots, overflow to the stack, variadic calls, callbacks and all 128 bits of
each preserved register. Both files use Clang by default. Pass
`FP_ABI_INPUTS="path/to/caller.o path/to/callee.o"` to run cross-compiled
objects from different compilers. The full `test-mmu` target includes this check.

A separate Icarus test checks 65,536
vectors each for `mul8x4`, `addsat.b`, `vmuln.b` and `vmula.b` against
integer arithmetic.
The MMU tests exercise forwarding and register aliasing for
`crc32.w`. The Linux CRC test covers every bit of a word followed
by a stream of pseudorandom words. Another test checks
100,449 unsigned divisions, including zero divisors, powers of two and
random full-width operands. The binary32 test compares the Verilated
unit and the integer model in `emulator/src/c33_float.h` with the host's
IEEE arithmetic and explicit C33 NaN and overflow rules. It checks
1,836,504 results, including ties, cancellation and gradual underflow.
`c33-double` does the same for 8,272,800 double-precision operations,
and takes a seed and a round count for longer runs.

The synthesis top is `c33_core`. For another synthesis tool, run
`make -C rtl build/c33_decode.svh`, add `rtl/build` to the include path
and read `rtl/c33_float.sv` alongside `rtl/c33_core.sv`. `EXTENDED=1` also
uses `rtl/c33_vector.sv`.

`make -C rtl primer-perf` runs loops from the same `ubench.S` used to
measure the original hardware, with the Primer's cache in front of a modeled
DDR3 application port. It reports steady-state cycles per pass for code in
internal video RAM and external RAM, and derives relative speed from the
CPU clocks. `PRIMER_PERF_MHZ` sets the modeled FPGA CPU clock (60 by
default) and `PRIMER_PERF_DDR_READ_CLOCKS` the DDR3 read latency. The
[board notes](boards/tang_primer_20k/README.md#performance) hold the
results.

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

The fabric of every FPGA target is `wikireader_fabric.sv`: the core,
internal RAM, the boot ROM, the I/O block and the LCD controller, with ports
for the board's external memory, display scanner, SD card and console.
`wikireader_sdram_system.sv` (the fabric with SDR SDRAM),
`wikireader_ctp.sv` (touch reports from a keyboard) and
`wikireader_row_scanner.sv` (guest rows for a display) are common to the
[OneChipBook-12](boards/onechipbook12/README.md) and
[MiSTer](boards/mister/README.md) targets. The
[KV260](../kv260/README.md) has a separate machine for the C33ext core.

The [Tang Primer 20K Dock open DDR3 build](boards/tang_primer_20k/README.md#full-wikireader-with-open-ddr3)
uses HDMI and a USB mouse. Yosys, nextpnr and patched Apicula build the
bitstream. The CPU and pixels share a 64.8 MHz clock. The DDR3 controller
runs at 97.875 MHz. Both clocks pass [post-route timing](boards/tang_primer_20k/README.md#logic-and-timing).
The [16 KiB cache](boards/tang_primer_20k/README.md#l1-cache-decision)
serves all 128 MiB of DDR3.

The Primer and OneChipBook triple the 240×208 image to 720×624 and
center it on a 1024×768 display. Linux can use all 1024×768 pixels on
either board. The OneChipBook's [PS/2 keyboard](boards/onechipbook12/README.md#keyboard)
also controls a pointer for the original touchscreen interface.

The board simulations start from the reset ROM and the SPI flash contents,
match the reference search keyboard and the result of typing `apple`, and
can draw the guest on a 480×272 RGB raster with a GT911 touch panel. At
60 MHz, the clock of the original S1C33E07, the simulated Primer reaches the
keyboard and renders an article photo sooner than the reference model of the
original hardware. The
[performance section](boards/tang_primer_20k/README.md#performance)
records the timings and the reproduction commands. The
[Adafruit #1591 carrier](../Circuits/primer20k-adafruit1591/README.md) reuses
the same Primer module and its DDR3 and microSD connections. It has a separate
display connector and a TSC2007 resistive touch controller. Its project notes
describe the changes needed for a carrier-specific bitstream.

## Connect memory and interrupts

- Assert active-high `reset` for a rising clock edge. The first transaction
  after reset reads vector zero from `RESET_TTBR` (default `0x00c00000`),
  whose low ten address bits are cleared. The word at that address supplies
  the initial PC.
- The instruction port reads halfwords. The memory registers `i_addr` on a
  rising edge with `i_req` high. In the following cycle `i_ready` reports
  whether `i_rdata` holds that halfword. While `i_ready` is low the core
  repeats the request, and a redirect can replace it with another address.
- The data port carries loads, stores, stack transfers, and exception
  frames. A request is accepted on a rising edge with `d_req` high and
  `d_busy` low, while the previous request is absent or completing in that
  cycle. The response arrives with `d_ready` in a later cycle. `d_addr` is a
  byte address and `d_size` is 0 for a byte, 1 for a halfword, or 2 for a
  word. Read and write values are right-justified, with little-endian byte
  order. The reset vector is read through the data port.
- A store to code already in the fetch queue is seen by the queued copy
  only after a redirect. Self-modifying code must branch between the
  store and the patched instruction.
- Hold `irq_valid`, `irq_vector`, and `irq_level` stable until the core
  pulses `irq_ack` or the interrupt controller withdraws the request.
  A maskable interrupt requires `PSR.IE` and a priority greater than
  `PSR.IL`. The request is registered once before the comparison. Drive `nmi` with a synchronous rising edge after software
  initializes SP. The core defers interrupt entry across prefixes and delay
  slots. A pending interrupt or `wake` can clear `sleeping`.
- `retire_valid` pulses with `retire_pc` and `retire_insn` for the last
  instruction retired on an edge. When `retire_pair` is high, the word at
  `retire_pc - 2` retired with it. The low 13 bits of that first word
  are in `retire_prefix`. External interrupt entry doesn't emit
  a retirement.
