PYTHON   ?= python3
IVERILOG ?= iverilog
VVP      ?= vvp
YOSYS    ?= yosys
VERILATOR ?= verilator
VERILATOR_JOBS ?= 4
NEXTPNR  ?= nextpnr-himbaechel
# router2 of the 2026-12-28 OSS CAD Suite converges on some seeds of the
# DDR3 build only, with a lower clock; router1 routes every seed tried.
NEXTPNR_FLAGS ?= --router router1
GOWIN_PACK ?= gowin_pack
# The classic C33: the WikiReader, the Primer and the OneChipBook.
CROSS_COMPILE ?= c33-epson-elf-
# C33ext programs.
C33MMU_BIN ?= $(abspath ../host-tools/toolchain-c33/work/llvm-build/bin)
CFLAGS   ?= -O2 -Wall -Wextra

EMU := ../emulator
EMU_MODULES := c33 frontend mem elf uart sdcard periph lcd display touch timer wdt \
	itc cmu port eeprom sdramc cachesim dma ethernet model
EMU_OBJS := $(addprefix build/sim/,$(addsuffix .o,$(EMU_MODULES)))
EMU_JIT_OBJS := build/sim/c33_jit.o build/sim/c33_jit_enter.o
SDL_CFLAGS = $(shell pkg-config --cflags sdl2)
SDL_LIBS = $(shell pkg-config --libs sdl2)
RTL := c33_core.sv c33_float.sv
SYSTEM_RTL := $(RTL) wikireader_lcdc.sv system_sim.sv
PRIMER := boards/tang_primer_20k
BOOT_IO_RTL := wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
	wikireader_spi.sv wikireader_flash.sv wikireader_timer16.sv wikireader_watchdog.sv wikireader_itc.sv wikireader_sd_dma.sv \
	wikireader_reg_ram.sv wikireader_ethernet.sv
PRIMER_RTL := $(RTL) $(BOOT_IO_RTL) wikireader_lcdc.sv wikireader_fabric.sv $(PRIMER)/panel_480x272.sv
PRIMER_TOUCH_RTL := wikireader_ctp.sv $(PRIMER)/i2c_byte.sv $(PRIMER)/gt911.sv $(PRIMER)/touch_input.sv
PRIMER_STOCK_RTL = $(PRIMER_RTL) $(PRIMER_FLASH_RTL) $(PRIMER_TOUCH_RTL) $(PRIMER)/ddr3_cache.sv wikireader_video_rows.sv $(PRIMER)/dvi_output.sv $(PRIMER)/usb_host.sv $(PRIMER)/usb_pointer.sv $(PRIMER)/stock_soc.sv
PRIMER_PART := GW2A-LV18PG256C8/I7
PRIMER_FAMILY := GW2A-18C
# The cache of the cache tests holds 2^PRIMER_CACHE_INDEX_BITS lines of 16
# bytes. The Primer has 10.
PRIMER_CACHE_INDEX_BITS ?= 10
# The core the c33_test targets check: c33_core.sv (pipelined) or
# c33_core_mc.sv (multi-cycle).
C33_TEST_CORE ?= c33_core.sv
C33_TEST_VVP := build/c33_test$(if $(filter-out c33_core.sv,$(C33_TEST_CORE)),-$(basename $(C33_TEST_CORE))).vvp
PRIMER_PERF_VVP := build/primer-perf.vvp
PRIMER_PERF_MHZ ?= 60
PRIMER_PERF_DDR_READ_CLOCKS ?= 5
UBENCH_ASM := ../nuttx/overlay/apps/system/bench/ubench.S
UBENCH_DEVICE := ../nuttx/overlay/nuttx/boards/c33/s1c33e07/wikireader/tools/ubench-device.txt
DECODE := build/c33_decode.svh
TABLES := $(EMU)/c33_forms.h $(EMU)/c33_pe_valid.h
ORACLE := $(EMU)/src/c33.c $(EMU)/src/frontend.c $(EMU)/src/model.c
ORACLE_HEADERS := $(wildcard $(EMU)/src/*.h) $(TABLES) $(EMU)/c33_syscalls.h

.DELETE_ON_ERROR:
.PHONY: primer-perf primer-sd-dma-test primer-flash-test primer-bram-test onechipbook12-test onechipbook12-keyboard-test mister-test mister-project mister-rbf
.PHONY: all test test-random test-compiled test-mmu system-sim test-stock primer-ddr3-test primer-runtime-test primer-dvi-test primer-usb-test primer-usb-pointer-test primer-touch-test FORCE synth clean

all: test

build:
	mkdir -p $@

$(DECODE): gen_decode.py $(TABLES) | build
	$(PYTHON) gen_decode.py $(EMU) > $@

build/reference: reference.c $(ORACLE) $(ORACLE_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ reference.c $(ORACLE) $(LDFLAGS)

$(C33_TEST_VVP): $(C33_TEST_CORE) c33_float.sv c33_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Wall -Ibuild -s c33_test -o $@ $(filter %.sv,$^)

test: build/reference $(C33_TEST_VVP)
	build/reference build/ram.bin > build/trace.txt
	$(VVP) $(C33_TEST_VVP) +no_wait
	$(VVP) $(C33_TEST_VVP)

# Random programs with interrupts at arbitrary retirements.
RANDOM_SEEDS ?= 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16
test-random: build/reference $(C33_TEST_VVP)
	@set -e; for seed in $(RANDOM_SEEDS); do \
		build/reference build/random-ram.bin random $$seed > build/random-trace.txt; \
		$(VVP) $(C33_TEST_VVP) +no_wait +image=build/random-ram.bin +trace=build/random-trace.txt | grep matched; \
		$(VVP) $(C33_TEST_VVP) +image=build/random-ram.bin +trace=build/random-trace.txt | grep matched; \
	done

build/smoke.elf: smoke.c Makefile | build
	$(CROSS_COMPILE)gcc -O2 -mc33pe -ffreestanding -nostdlib \
		-Wl,-Ttext,0x400,-e,_start -o $@ $<

build/smoke.bin: build/smoke.elf
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

test-compiled: build/reference $(C33_TEST_VVP) build/smoke.bin
	build/reference build/compiled-ram.bin build/smoke.bin > build/compiled-trace.txt
	$(VVP) $(C33_TEST_VVP) +no_wait +image=build/compiled-ram.bin +trace=build/compiled-trace.txt
	$(VVP) $(C33_TEST_VVP) +image=build/compiled-ram.bin +trace=build/compiled-trace.txt

build/sim:
	mkdir -p $@

build/sim/%.o: $(EMU)/src/%.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# The Ethernet model with its user-mode network, for the board simulations
# that carry frames.
SLIRP_CFLAGS = $(shell pkg-config --cflags slirp)
SLIRP_LIBS = $(shell pkg-config --libs slirp)
build/sim/ethernet-slirp.o: $(EMU)/src/ethernet.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SLIRP_CFLAGS) -DWREMU_SLIRP -MMD -MP -c $< -o $@

PRIMER_TEST_OBJS := $(filter-out build/sim/ethernet.o,$(EMU_OBJS)) build/sim/ethernet-slirp.o

build/sim/c33_jit_enter.o: $(EMU)/src/c33_jit_enter.S Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/sim/main.o: $(EMU)/src/main.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP \
		-Dc33_step=c33_rtl_step -Dc33_reset=c33_rtl_reset -Dlcd_write_pgm=c33_rtl_lcd_write_pgm -c $< -o $@

build/sim/main-ref.o: $(EMU)/src/main.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP -c $< -o $@

-include $(EMU_OBJS:.o=.d) build/sim/c33_jit.d build/sim/main.d build/sim/main-ref.d

build/wremu-reference: build/sim/main-ref.o $(EMU_OBJS) $(EMU_JIT_OBJS)
	$(CC) -o $@ $^ $(SDL_LIBS) $(LDFLAGS)

system-sim: build/wremu-rtl

build/wremu-rtl: $(SYSTEM_RTL) $(DECODE) system_sim.cpp build/sim/main.o $(EMU_OBJS) $(EMU_JIT_OBJS) Makefile
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated \
		--top-module wikireader_sim --prefix Vc33RTL -Ibuild \
		-CFLAGS "-I$(abspath $(EMU)/src)" \
		-LDFLAGS "$(abspath build/sim/main.o $(EMU_OBJS) $(EMU_JIT_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(SYSTEM_RTL) $(abspath system_sim.cpp)

# The C33ext core and the translation unit against the C model, in
# lockstep: kv260/MMU.md, section 11.1.
MMU_RTL := $(RTL) c33_vector.sv c33_mmu.sv mmu_sim.sv
MMU_ORACLE_OBJS := build/sim/c33.o build/sim/frontend.o build/sim/model.o
MMU_STALL_SEEDS ?= 1 2 3 4

build/mmu_test.elf build/scalar_test.elf: build/%.elf: %.S mmu_test.h mmu_test.ld | build
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-none-elf -c -o $(@:.elf=.o) $<
	$(C33MMU_BIN)/ld.lld -n -T mmu_test.ld -o $@ $(@:.elf=.o)

# Run two separate translation units, or pass a GCC/Clang pair of objects
# in FP_ABI_INPUTS. Keep the image and stack in the test RAM window.
FP_ABI_INPUTS ?= $(addprefix ../host-tools/toolchain-c33/tests/abi/fp-,caller.c callee.c)
.PHONY: test-fp-abi
test-fp-abi: build/mmu-lockstep
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-linux-musl -O2 -ffreestanding \
		-ffp-contract=off -fno-pic -nostdlib -static -fuse-ld=lld \
		-Wl,-n,--image-base=0x10010000 -o build/fp_abi.elf fp_abi.S $(FP_ABI_INPUTS)
	build/mmu-lockstep build/fp_abi.elf --stall 17

# A random program of vector instructions, loads and stores.
build/vector_test.elf: vector_test.py mmu_test.h mmu_test.ld | build
	$(PYTHON) vector_test.py 1 > build/vector_test.S
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-none-elf -I. -c -o build/vector_test.o build/vector_test.S
	$(C33MMU_BIN)/ld.lld -n -T mmu_test.ld -o $@ build/vector_test.o

build/mmu-lockstep: $(MMU_RTL) $(DECODE) mmu_lockstep.cpp mmu_test.h $(MMU_ORACLE_OBJS) Makefile
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated-mmu \
		--top-module c33_mmu_sim --prefix Vc33MMU -Ibuild \
		-CFLAGS "-I$(abspath $(EMU)/src) -I$(abspath .)" \
		-LDFLAGS "$(abspath $(MMU_ORACLE_OBJS)) $(LDFLAGS)" \
		-o $(abspath $@) $(MMU_RTL) $(abspath mmu_lockstep.cpp)

build/mmu-tlb.vvp: c33_mmu.sv mmu_tlb_test.sv | build
	$(IVERILOG) -g2012 -s mmu_tlb_test -o $@ $^

build/mmu-tlb64.vvp: c33_mmu.sv mmu_tlb_test.sv | build
	$(IVERILOG) -g2012 -s mmu_tlb_test -Pmmu_tlb_test.TLB_ENTRIES=64 -o $@ $^

build/c33-pixel.vvp: c33_core.sv c33_pixel_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Ibuild -s c33_pixel_test -o $@ c33_core.sv c33_pixel_test.sv

build/c33-divrem.vvp: c33_core.sv c33_divrem_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Ibuild -s c33_divrem_test -o $@ c33_core.sv c33_divrem_test.sv

build/c33-float: c33_float.sv c33_float_test.cpp $(EMU)/src/c33_float.h Makefile | build
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated-float \
		--top-module c33_float --prefix Vc33Float -CFLAGS "-I$(abspath $(EMU)/src)" \
		-o $(abspath $@) c33_float.sv $(abspath c33_float_test.cpp)

build/c33-double: c33_float.sv c33_double_test.cpp $(EMU)/src/c33_float.h Makefile | build
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated-double -O3 \
		--top-module c33_double --prefix Vc33Double -CFLAGS "-O2 -I$(abspath $(EMU)/src)" \
		-o $(abspath $@) c33_float.sv $(abspath c33_double_test.cpp)

test-mmu: test-fp-abi build/mmu_test.elf build/scalar_test.elf build/vector_test.elf build/mmu-tlb.vvp build/mmu-tlb64.vvp \
		build/c33-pixel.vvp build/c33-divrem.vvp build/c33-float build/c33-double
	build/c33-float
	build/c33-double
	$(VVP) build/mmu-tlb.vvp
	$(VVP) build/mmu-tlb64.vvp
	$(VVP) build/c33-pixel.vvp
	$(VVP) build/c33-divrem.vvp
	@set -e; for final in 0 1 2; do \
		for seed in 0 $(MMU_STALL_SEEDS); do \
			result=$$(build/mmu-lockstep build/mmu_test.elf --check-copy-pairs --final $$final --stall $$seed) || \
				{ printf '%s\n' "$$result" >&2; exit 1; }; \
			printf '%s\n' "$$result" | tail -1; \
		done; \
	done
	@set -e; for seed in 0 $(MMU_STALL_SEEDS); do \
		build/mmu-lockstep build/scalar_test.elf --stall $$seed; \
		build/mmu-lockstep build/vector_test.elf --stall $$seed; \
	done

test-stock: build/wremu-reference build/wremu-rtl
	$(PYTHON) test_stock.py --reference build/wremu-reference --rtl build/wremu-rtl \
		--flash "$(FLASH)" --card "$(CARD)" --keys "$(KEYS)" --out build/stock

PRIMER_STOCK := build/primer-stock
PRIMER_FLASH_RTL := $(PRIMER_STOCK)/flash_payload.sv

$(PRIMER_STOCK): | build
	mkdir -p $@

$(PRIMER_STOCK)/boot.elf: $(PRIMER)/boot.c Makefile | $(PRIMER_STOCK)
	$(CROSS_COMPILE)gcc -Os -mc33pe -ffreestanding -fno-delete-null-pointer-checks -nostdlib \
		-Wl,-Ttext,0xc00400,-e,_start -o $@ $<

$(PRIMER_STOCK)/boot.bin: $(PRIMER_STOCK)/boot.elf
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

$(PRIMER_STOCK)/boot.hex: $(PRIMER_STOCK)/boot.bin
	$(PYTHON) -c 'from pathlib import Path; p = Path("$<").read_bytes(); assert 0 < len(p) <= 1024; p = p.ljust(1024, bytes(1)); print("\n".join(p[i:i+4][::-1].hex() for i in range(0, len(p), 4)))' > $@

# OneChipBook shares a 128-word block with the fetch cache. Reject a
# boot image that would put code in the writable half or beyond it.
$(PRIMER_STOCK)/boot-cache.hex: $(PRIMER_STOCK)/boot.hex
	@awk 'NR > 64 && $$0 != "00000000" {exit 1} END {if (NR != 256) exit 1}' $< || \
		{ echo "Expected a 1 KiB boot image padded with zeros after byte 256" >&2; exit 1; }
	head -n 128 $< > $@

$(PRIMER_STOCK)/ram.hex: | $(PRIMER_STOCK)
	$(PYTHON) -c 'print("00000000\n" * 5632, end="")' > $@

$(PRIMER_STOCK)/flash.stamp: FORCE pack_flash.py $(FLASH) | $(PRIMER_STOCK)
	$(PYTHON) pack_flash.py "$(FLASH)" $(PRIMER_STOCK)
	@p="$(PRIMER_STOCK)"; cksum "$$p/flash-map.hex" "$$p/flash-data.hex" "$(PRIMER_FLASH_RTL)" > "$$p/flash.tmp"; \
		if ! cmp -s "$$p/flash.tmp" "$@"; then mv "$$p/flash.tmp" "$@"; else rm "$$p/flash.tmp"; fi

build/primer-flash-test.vvp: $(PRIMER)/flash_test.sv wikireader_flash.sv $(PRIMER_STOCK)/flash.stamp
	$(IVERILOG) -g2012 -Wall -s primer_flash_test -o $@ $(filter %.sv,$^) $(PRIMER_FLASH_RTL)

primer-flash-test: build/primer-flash-test.vvp
	$(VVP) $< "+flash=$(FLASH)"

# Board check of block RAM contents: see bram_test.sv and bram_check.py.
PRIMER_BRAM := build/primer-bram-test

$(PRIMER_BRAM): | build
	mkdir -p $@

$(PRIMER_BRAM)/synth.json: $(PRIMER)/bram_test.sv $(PRIMER_STOCK)/flash.stamp | $(PRIMER_BRAM)
	$(YOSYS) -Q -p 'read_verilog -sv $< $(PRIMER_FLASH_RTL); synth_gowin -top primer_bram_test -family gw2a -json $@'

$(PRIMER_BRAM)/pins.cst: $(PRIMER)/primer.cst | $(PRIMER_BRAM)
	grep -E '"(clk|reset_n|led_n\[[01]\]|uart_tx)"' $< > $@

$(PRIMER_BRAM)/routed.json: $(PRIMER_BRAM)/synth.json $(PRIMER_BRAM)/pins.cst
	$(NEXTPNR) $(NEXTPNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(PRIMER_BRAM)/pins.cst \
		--freq 27 --json $< --write $@

$(PRIMER_BRAM)/bram-test.fs: $(PRIMER_BRAM)/routed.json
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<

primer-bram-test: $(PRIMER_BRAM)/bram-test.fs

PRIMER_CACHE_TEST := build/primer-ddr3-test$(if $(filter-out 10,$(PRIMER_CACHE_INDEX_BITS)),-cache$(PRIMER_CACHE_INDEX_BITS)).vvp
$(PRIMER_CACHE_TEST): $(PRIMER)/ddr3_cache.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -Pprimer_ddr3_test.INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) -o $@ $^

primer-ddr3-test: $(PRIMER_CACHE_TEST)
	$(VVP) $< +prefetch_store
	$(VVP) $<

$(PRIMER_PERF_VVP): $(RTL) $(DECODE) $(PRIMER)/ddr3_cache.sv $(PRIMER)/perf_test.sv
	$(IVERILOG) -g2012 -Ibuild -s primer_perf_test -o $@ $(filter %.sv,$^)

build/primer-perf.o: $(UBENCH_ASM) | build
	$(CROSS_COMPILE)gcc -mc33pe -c -o $@ $<

build/primer-perf.bin: build/primer-perf.o
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

primer-perf: $(PRIMER_PERF_VVP) build/primer-perf.o build/primer-perf.bin
	$(PYTHON) $(PRIMER)/perf.py --cpu-mhz $(PRIMER_PERF_MHZ) --ddr-read-clocks $(PRIMER_PERF_DDR_READ_CLOCKS) \
		--nm "$(CROSS_COMPILE)nm" --vvp "$(VVP)" $^ $(UBENCH_DEVICE)

build/primer-runtime-test.vvp: $(PRIMER)/runtime_test.sv wikireader_timer16.sv wikireader_itc.sv wikireader_console.sv wikireader_gpio.sv wikireader_reg_ram.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_runtime_test -o $@ $^

primer-runtime-test: build/primer-runtime-test.vvp
	$(VVP) $<

build/primer-dvi-test.vvp: $(PRIMER)/dvi_test.sv wikireader_video_rows.sv $(PRIMER)/dvi_output.sv | build
	$(IVERILOG) -g2012 -s primer_dvi_test -o $@ $^

primer-dvi-test: build/primer-dvi-test.vvp
	$(VVP) -n $<

.PHONY: native-video-test
native-video-test: boards/native_video_test.sv wikireader_video_rows.sv wikireader_row_scanner.sv \
		boards/onechipbook12/vga_1024x768.sv $(PRIMER)/dvi_output.sv | build
	$(IVERILOG) -g2012 -s native_video_test -o build/native-vga.vvp $^
	$(VVP) -n build/native-vga.vvp
	$(IVERILOG) -g2012 -s native_video_test -Pnative_video_test.PRIMER=1 -o build/native-dvi.vvp $^
	$(VVP) -n build/native-dvi.vvp

build/primer-usb-test-fs.vvp: $(PRIMER)/usb_test.sv $(PRIMER)/usb_host.sv | build
	$(IVERILOG) -g2012 -s primer_usb_test -o $@ $^

build/primer-usb-test-ls.vvp: $(PRIMER)/usb_test.sv $(PRIMER)/usb_host.sv | build
	$(IVERILOG) -g2012 -s primer_usb_test -Pprimer_usb_test.LOW_SPEED=1 -o $@ $^

build/primer-usb-test-fs64.vvp: $(PRIMER)/usb_test.sv $(PRIMER)/usb_host.sv | build
	$(IVERILOG) -g2012 -s primer_usb_test -Pprimer_usb_test.MAX_PACKET=64 -o $@ $^

# The USB mouse host against a model PHY and mouse at full speed with 8 and
# 64 byte control packets and at low speed.
primer-usb-test: build/primer-usb-test-fs.vvp build/primer-usb-test-ls.vvp build/primer-usb-test-fs64.vvp
	$(VVP) -n build/primer-usb-test-fs.vvp
	$(VVP) -n build/primer-usb-test-fs64.vvp
	$(VVP) -n build/primer-usb-test-ls.vvp

build/primer-usb-pointer-test.vvp: $(PRIMER)/usb_pointer_test.sv $(PRIMER)/usb_pointer.sv wikireader_ctp.sv | build
	$(IVERILOG) -g2012 -s primer_usb_pointer_test -o $@ $^

# The USB mouse as touches and buttons, with the CTP reports decoded.
primer-usb-pointer-test: build/primer-usb-pointer-test.vvp
	$(VVP) -n $<

# Bench test of the USB mouse host on the Dock, reporting over the USB serial
# port at 115200 baud. See usb_bench.sv.
PRIMER_USB_BENCH := build/primer-usb-bench

$(PRIMER_USB_BENCH):
	mkdir -p $@

$(PRIMER_USB_BENCH)/synth.json: $(PRIMER)/usb_host.sv $(PRIMER)/usb_bench.sv | $(PRIMER_USB_BENCH)
	$(YOSYS) -Q -l $(PRIMER_USB_BENCH)/synth.log -p 'read_verilog -sv $^; synth_gowin -top primer_usb_bench -family gw2a -json $@'

$(PRIMER_USB_BENCH)/pins.cst: $(PRIMER)/primer.cst $(PRIMER)/usb.cst | $(PRIMER_USB_BENCH)
	grep -E '"(clk|led_n\[[01]\]|uart_tx)"' $(PRIMER)/primer.cst > $@
	cat $(PRIMER)/usb.cst >> $@

$(PRIMER_USB_BENCH)/routed.json: $(PRIMER_USB_BENCH)/synth.json $(PRIMER_USB_BENCH)/pins.cst $(PRIMER)/usb_bench.sdc
	$(NEXTPNR) $(NEXTPNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(PRIMER_USB_BENCH)/pins.cst --sdc $(PRIMER)/usb_bench.sdc --json $< --write $@ --log $(PRIMER_USB_BENCH)/route.log

$(PRIMER_USB_BENCH)/usb-bench.fs: $(PRIMER_USB_BENCH)/routed.json
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<

.PHONY: primer-usb-bench
primer-usb-bench: $(PRIMER_USB_BENCH)/usb-bench.fs

build/primer-touch-test.vvp: $(PRIMER)/touch_test.sv $(PRIMER_TOUCH_RTL) | build
	$(IVERILOG) -g2012 -Wall -s primer_touch_test -o $@ $^

primer-touch-test: build/primer-touch-test.vvp
	$(VVP) $<

build/primer-sd-dma-test.vvp: $(PRIMER)/sd_dma_test.sv wikireader_sd_dma.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_sd_dma_test -o $@ $^

primer-sd-dma-test: build/primer-sd-dma-test.vvp
	$(VVP) $<
	$(IVERILOG) -g2012 -s primer_sd_dma_test -Pprimer_sd_dma_test.RAM_BITS=27 \
		-o build/primer-sd-dma-128.vvp $(PRIMER)/sd_dma_test.sv wikireader_sd_dma.sv
	$(VVP) build/primer-sd-dma-128.vvp

# The fabric with SDR SDRAM, the system of the OneChipBook-12 and MiSTer,
# with their keyboards' touch reports and their displays' row scanner.
SDRAM_SYSTEM_RTL := wikireader_fabric.sv wikireader_sdram.sv wikireader_sdram_system.sv wikireader_ctp.sv \
	wikireader_row_scanner.sv

# OneChipBook-12: the SDRAM system with the board's EPCS boot flash bridge,
# keyboard link and VGA output, booted from FLASH through Grifo against CARD.
# The keyboard controller runs its firmware.
OCB := boards/onechipbook12
OCB_BUILD := build/onechipbook12
OCB_RTL := c33_core_mc.sv $(filter-out wikireader_flash.sv,$(BOOT_IO_RTL)) wikireader_lcdc.sv \
	$(SDRAM_SYSTEM_RTL) \
	wikireader_video_rows.sv $(OCB)/epcs_flash.sv $(OCB)/vga_1024x768.sv $(OCB)/keyboard.sv $(OCB)/lane_ram.sv $(OCB)/system.sv
OCB_TEST := $(OCB_BUILD)/test
OCB_MCU := $(OCB)/keyboard-mcu
OCB_MCU_BUILD := $(abspath $(OCB_BUILD)/keyboard-mcu)

$(OCB_BUILD): | build
	mkdir -p $@

$(OCB_BUILD)/epcs-boot.hex: FORCE | $(OCB_BUILD)
	$(PYTHON) -c 'import sys; d = open(sys.argv[1], "rb").read(); assert len(d) == 65536; print("\n".join(f"{b:02x}" for b in d))' "$(FLASH)" > $@.tmp
	@if ! cmp -s $@.tmp $@; then mv $@.tmp $@; else rm $@.tmp; fi

$(OCB_MCU_BUILD)/keyboard.bin $(OCB_MCU_BUILD)/stc8.o: $(wildcard $(OCB_MCU)/*.[ch]) | $(OCB_BUILD)
	$(MAKE) -C $(OCB_MCU) B=$(OCB_MCU_BUILD) $@

$(OCB_TEST): $(OCB_MCU_BUILD)/keyboard.bin $(OCB_MCU_BUILD)/stc8.o $(OCB_RTL) $(OCB)/sim/cyclone_asmiblock.sv $(OCB)/system_test.cpp boards/board_test.h $(DECODE) $(EMU_OBJS) Makefile | $(OCB_BUILD) $(PRIMER_STOCK)/boot-cache.hex
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(OCB_BUILD)/verilated \
		--top-module onechipbook12_system -Ibuild -O3 \
		-CFLAGS "-I$(abspath $(EMU)/src) -I$(abspath $(OCB)) -DKEYBOARD_BIN=$(OCB_MCU_BUILD)/keyboard.bin" -LDFLAGS "$(abspath $(EMU_OBJS)) $(OCB_MCU_BUILD)/stc8.o $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(OCB_RTL) $(OCB)/sim/cyclone_asmiblock.sv $(abspath $(OCB)/system_test.cpp)

onechipbook12-test: $(OCB_TEST) $(PRIMER_STOCK)/boot-cache.hex $(PRIMER_STOCK)/ram.hex $(OCB_BUILD)/epcs-boot.hex
	$(OCB_TEST) $(OCB_TEST_FLAGS) "$(CARD)" $(OCB_BUILD)/guest.pgm $(OCB_BUILD)/screen.pgm

.PHONY: spi-test
spi-test: wikireader_spi_test.sv wikireader_spi.sv | build
	$(IVERILOG) -g2012 -s wikireader_spi_test -o build/spi-test.vvp $^
	$(VVP) -n build/spi-test.vvp

.PHONY: onechipbook12-smoke onechipbook12-boot-rom-test
onechipbook12-smoke: FLASH ?= ../samo-lib/mbr/flash.rom
onechipbook12-smoke: spi-test primer-sd-dma-test primer-runtime-test onechipbook12-boot-rom-test

# Use the board's behavioral RAM models for the ROM and fetch collisions.
onechipbook12-boot-rom-test: $(DECODE) $(PRIMER_STOCK)/boot-cache.hex $(OCB_BUILD)/epcs-boot.hex
	$(IVERILOG) -g2012 -DVERILATOR -Ibuild -s boot_rom_test -o $(OCB_BUILD)/boot-rom.vvp \
		$(OCB)/boot_rom_test.sv $(OCB_RTL) $(OCB)/sim/cyclone_asmiblock.sv
	$(VVP) -n $(OCB_BUILD)/boot-rom.vvp

# The firmware of the keyboard controller against keyboard.sv.
onechipbook12-keyboard-test: | $(OCB_BUILD)
	$(MAKE) -C $(OCB_MCU) B=$(OCB_MCU_BUILD) check

# The watchdog with the register sequences of Grifo and Linux.
.PHONY: watchdog-test
watchdog-test: wikireader_watchdog_test.sv wikireader_watchdog.sv | build
	$(IVERILOG) -g2012 -Wall -Wno-timescale -s wikireader_watchdog_test -o build/watchdog-test.vvp $^
	$(VVP) -n build/watchdog-test.vvp

# The Ethernet MAC against a model of an RMII PHY, with a ring of two
# transmit and five receive buffers and one of four and eight.
.PHONY: ethernet-test
build/ethernet-test-%.vvp: wikireader_ethernet_test.sv wikireader_ethernet.sv | build
	$(IVERILOG) -g2012 -Wall -Wno-timescale -s wikireader_ethernet_test \
		-Pwikireader_ethernet_test.TXB=$(word 1,$(subst -, ,$*)) \
		-Pwikireader_ethernet_test.RXB=$(word 2,$(subst -, ,$*)) -o $@ $^

ethernet-test: build/ethernet-test-2-5.vvp build/ethernet-test-4-8.vvp
	$(VVP) -n build/ethernet-test-2-5.vvp
	$(VVP) -n build/ethernet-test-4-8.vvp

# MiSTer: the fabric with the SDRAM module, MiSTer's SPI-mode SD card on
# hps_io's sector interface and 15 kHz video, booted from FLASH through
# Grifo against CARD.
MISTER := boards/mister
MISTER_BUILD := build/mister
MISTER_SYS := $(MISTER_BUILD)/Template_MiSTer/sys
MISTER_RTL := $(RTL) $(BOOT_IO_RTL) $(PRIMER_FLASH_RTL) wikireader_lcdc.sv \
	$(SDRAM_SYSTEM_RTL) \
	$(MISTER)/sd_card.sv $(MISTER)/lane_ram.sv $(MISTER)/input.sv $(MISTER)/video.sv $(MISTER)/system.sv
MISTER_TEST := $(MISTER_BUILD)/test

$(MISTER_SYS)/sd_card.sv: $(MISTER)/fetch-sys.sh | build
	$(MISTER)/fetch-sys.sh
	touch $@

$(MISTER_TEST): $(filter-out $(PRIMER_FLASH_RTL),$(MISTER_RTL)) $(MISTER)/sim/altsyncram.sv $(MISTER)/system_test.cpp \
		boards/board_test.h \
		$(PRIMER_STOCK)/flash.stamp $(DECODE) Makefile
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(MISTER_BUILD)/verilated \
		--top-module mister_system -Ibuild -O3 -Wno-fatal -Wno-lint -Wno-style -Wno-MULTIDRIVEN \
		-CFLAGS "-I$(abspath $(EMU)/src)" \
		-o $(abspath $@) $(MISTER_RTL) $(MISTER)/sim/altsyncram.sv \
		$(abspath $(MISTER)/system_test.cpp)

mister-test: $(MISTER_TEST) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	$(MISTER_TEST) $(MISTER_TEST_FLAGS) "$(CARD)" $(MISTER_BUILD)/guest.pgm

# The Quartus project in build/mister/quartus: the framework's sys/, the
# project files, files.qip listing the fabric, and the $readmemh images at
# the paths the fabric names.
MISTER_QUARTUS := $(MISTER_BUILD)/quartus
MISTER_QUARTUS_SOURCES := $(shell find $(MISTER)/quartus -type f)

mister-project: $(filter-out $(PRIMER_FLASH_RTL),$(MISTER_RTL)) $(MISTER_SYS)/sd_card.sv $(MISTER_QUARTUS_SOURCES) \
		$(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp $(DECODE) Makefile
	mkdir -p $(MISTER_QUARTUS)/build/primer-stock
	rm -rf $(MISTER_QUARTUS)/sys $(MISTER_QUARTUS)/rtl
	cp -R $(MISTER_SYS) $(MISTER)/quartus/rtl $(MISTER_QUARTUS)/
	cp $(MISTER)/quartus/WikiReader.qpf $(MISTER)/quartus/WikiReader.qsf $(MISTER)/quartus/WikiReader.srf \
		$(MISTER)/quartus/WikiReader.sv $(MISTER)/quartus/WikiReader.sdc $(MISTER_QUARTUS)/
	cp $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash-map.hex $(PRIMER_STOCK)/flash-data.hex \
		$(MISTER_QUARTUS)/build/primer-stock/
	{ printf 'set_global_assignment -name SEARCH_PATH "%s"\n' "$(abspath build)"; \
	  for f in $(abspath $(MISTER_RTL)); do printf 'set_global_assignment -name SYSTEMVERILOG_FILE "%s"\n' "$$f"; done; \
	  printf 'set_global_assignment -name SYSTEMVERILOG_FILE WikiReader.sv\n'; \
	  printf 'set_global_assignment -name SDC_FILE WikiReader.sdc\n'; \
	  printf 'set_global_assignment -name QIP_FILE rtl/pll.qip\n'; } > $(MISTER_QUARTUS)/files.qip

# Compile the core in the Quartus VM (boards/mister/vm): output_files/WikiReader.rbf.
# Quartus writes its messages to build.log in the project; the errors,
# critical warnings and each step's result are printed.
mister-rbf: mister-project
	cd $(MISTER_QUARTUS) && $(abspath $(MISTER))/vm/run.sh sh -c \
	    'quartus_sh --flow compile WikiReader > build.log 2>&1; s=$$?; grep -E "^(Error|Critical Warning)|was (un)?successful" build.log; exit $$s'

synth: $(DECODE)
	$(YOSYS) -Q -p 'read_verilog -sv -Ibuild $(RTL); synth -top c33_core -noabc; check -assert; stat'

clean:
	rm -rf build

include $(PRIMER)/open_ddr3.mk
