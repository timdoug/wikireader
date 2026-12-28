PYTHON   ?= python3
IVERILOG ?= iverilog
VVP      ?= vvp
YOSYS    ?= yosys
VERILATOR ?= verilator
VERILATOR_JOBS ?= 4
NEXTPNR  ?= nextpnr-himbaechel
# router2 in the 2026-12-04 nextpnr did not converge on primer-stock (6,000
# iterations with a rising archfail count); router1 routes it in minutes.
NEXTPNR_FLAGS ?= --router router1
GOWIN_PACK ?= gowin_pack
GW_SH ?= gw_sh
CROSS_COMPILE ?= c33-epson-elf-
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
PRIMER_TOP := wikireader_primer20k
BOOT_IO_RTL := wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
	wikireader_spi.sv wikireader_flash.sv wikireader_timer16.sv wikireader_itc.sv wikireader_sd_dma.sv \
	wikireader_reg_ram.sv wikireader_ps2_port.sv wikireader_ethernet.sv
PRIMER_RTL := $(RTL) $(BOOT_IO_RTL) wikireader_lcdc.sv wikireader_fabric.sv $(PRIMER)/top.sv \
	$(PRIMER)/panel_480x272.sv
PRIMER_TOUCH_RTL := wikireader_ctp.sv $(PRIMER)/i2c_byte.sv $(PRIMER)/gt911.sv $(PRIMER)/touch_input.sv
PRIMER_STOCK_RTL = $(PRIMER_RTL) $(PRIMER_FLASH_RTL) $(PRIMER_TOUCH_RTL) $(PRIMER)/ddr3_cache.sv wikireader_video_rows.sv $(PRIMER)/dvi_output.sv $(PRIMER)/usb_host.sv $(PRIMER)/usb_pointer.sv $(PRIMER)/stock_soc.sv
PRIMER_PART := GW2A-LV18PG256C8/I7
PRIMER_FAMILY := GW2A-18C
PRIMER_RUN ?= build/primer-display
# The cache holds 2^PRIMER_CACHE_INDEX_BITS lines of 16 bytes.
PRIMER_CACHE_INDEX_BITS ?= 10
PRIMER_SD_DMA ?= 1
# The Ethernet MAC for the RTL8201F of the Dock, in the open DDR3 build.
PRIMER_ETHERNET ?= 0
PRIMER_STOCK_VARIANT := $(if $(filter-out 10,$(PRIMER_CACHE_INDEX_BITS)),-cache$(PRIMER_CACHE_INDEX_BITS))$(if $(filter 0,$(PRIMER_SD_DMA)),-no-sd-dma)$(if $(filter 1,$(PRIMER_ETHERNET)),-ethernet)
CORE_WIDE_FETCH ?= 0
# The core the c33_test targets check: c33_core.sv (pipelined) or
# c33_core_mc.sv (multi-cycle).
C33_TEST_CORE ?= c33_core.sv
C33_TEST_VVP := build/c33_test$(if $(filter-out c33_core.sv,$(C33_TEST_CORE)),-$(basename $(C33_TEST_CORE)))$(if $(filter 1,$(CORE_WIDE_FETCH)),-wide,).vvp
PRIMER_PERF_VVP := build/primer-perf$(if $(filter 1,$(CORE_WIDE_FETCH)),-wide,).vvp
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
.PHONY: all test test-random test-compiled test-mmu system-sim test-stock primer-display primer-display-test primer-stock primer-stock-test primer-stock-ui-test primer-stock-ddr3 primer-ddr3-test primer-runtime-test primer-dvi-test primer-usb-test primer-usb-pointer-test primer-touch-test FORCE synth clean

all: test

build:
	mkdir -p $@

$(DECODE): gen_decode.py $(TABLES) | build
	$(PYTHON) gen_decode.py $(EMU) > $@

build/reference: reference.c $(ORACLE) $(ORACLE_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ reference.c $(ORACLE) $(LDFLAGS)

$(C33_TEST_VVP): $(C33_TEST_CORE) c33_float.sv c33_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Wall -Ibuild -s c33_test -Pc33_test.WIDE_FETCH=$(CORE_WIDE_FETCH) -o $@ $(filter %.sv,$^)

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
# that carry frames (PRIMER_ETHERNET=1).
SLIRP_CFLAGS = $(shell pkg-config --cflags slirp)
SLIRP_LIBS = $(shell pkg-config --libs slirp)
build/sim/ethernet-slirp.o: $(EMU)/src/ethernet.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SLIRP_CFLAGS) -DWREMU_SLIRP -MMD -MP -c $< -o $@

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

# The extended core and the translation unit against the C model, in
# lockstep: kv260/MMU.md, section 11.1.
MMU_RTL := $(RTL) c33_mmu.sv mmu_sim.sv
MMU_ORACLE_OBJS := build/sim/c33.o build/sim/frontend.o build/sim/model.o
MMU_STALL_SEEDS ?= 1 2 3 4
MMU_LOCKSTEPS := build/mmu-lockstep build/mmu-lockstep-wide

build/mmu_test.elf: mmu_test.S mmu_test.h mmu_test.ld | build
	$(CROSS_COMPILE)gcc -mc33pe -c -o build/mmu_test.o mmu_test.S
	$(CROSS_COMPILE)ld -T mmu_test.ld -o $@ build/mmu_test.o

build/mmu-lockstep: MMU_WIDE = 0
build/mmu-lockstep-wide: MMU_WIDE = 1
$(MMU_LOCKSTEPS): $(MMU_RTL) $(DECODE) mmu_lockstep.cpp mmu_test.h $(MMU_ORACLE_OBJS) Makefile
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated-mmu-$(MMU_WIDE) \
		-GWIDE_FETCH=$(MMU_WIDE) \
		--top-module c33_mmu_sim --prefix Vc33MMU -Ibuild "-GLINE_STORE_BANKS=16'h01fe" \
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

test-mmu: $(MMU_LOCKSTEPS) build/mmu_test.elf build/mmu-tlb.vvp build/mmu-tlb64.vvp \
		build/c33-pixel.vvp build/c33-divrem.vvp build/c33-float build/c33-double
	build/c33-float
	build/c33-double
	$(VVP) build/mmu-tlb.vvp
	$(VVP) build/mmu-tlb64.vvp
	$(VVP) build/c33-pixel.vvp
	$(VVP) build/c33-divrem.vvp
	@set -e; for model in $(MMU_LOCKSTEPS); do \
		echo "$$model"; \
		for final in 0 1 2; do \
			for seed in 0 $(MMU_STALL_SEEDS); do \
				result=$$($$model build/mmu_test.elf --final $$final --stall $$seed) || \
					{ printf '%s\n' "$$result" >&2; exit 1; }; \
				printf '%s\n' "$$result" | tail -1; \
			done; \
		done; \
	done

test-stock: build/wremu-reference build/wremu-rtl
	$(PYTHON) test_stock.py --reference build/wremu-reference --rtl build/wremu-rtl \
		--flash "$(FLASH)" --card "$(CARD)" --keys "$(KEYS)" --out build/stock

build/primer-display.elf: $(PRIMER)/display_test.c Makefile | build
	$(CROSS_COMPILE)gcc -Os -mc33pe -ffreestanding -nostdlib \
		-Wl,-Ttext,0x400,-e,_start -o $@ $<

build/primer-display.bin: build/primer-display.elf
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

build/primer-display.hex: build/primer-display.bin
	$(PYTHON) -c 'from pathlib import Path; p = Path("$<").read_bytes(); assert 0 < len(p) <= 0x1c00; p = p.ljust(0x1c00, bytes(1)); print("@100"); print("\n".join(p[i:i+4][::-1].hex() for i in range(0, len(p), 4)))' > $@

build/primer-display-test.vvp: $(PRIMER_RTL) $(PRIMER)/display_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Wall -Ibuild -s primer_display_test -o $@ $(PRIMER_RTL) $(PRIMER)/display_test.sv

primer-display-test: build/primer-display-test.vvp build/primer-display.hex
	$(VVP) build/primer-display-test.vvp

$(PRIMER_RUN).json: $(PRIMER_RTL) $(DECODE) build/primer-display.hex
	$(YOSYS) -Q -p 'read_verilog -sv -defer -Ibuild $(PRIMER_RTL); synth_gowin -top $(PRIMER_TOP) -family gw2a -json $@'

$(PRIMER_RUN)-routed.json: $(PRIMER_RUN).json $(PRIMER)/primer.cst
	$(NEXTPNR) $(NEXTPNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(PRIMER)/primer.cst \
		--freq 27 --json $< --write $@ --report $(PRIMER_RUN)-timing.json

$(PRIMER_RUN).fs: $(PRIMER_RUN)-routed.json Makefile
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<

primer-display: $(PRIMER_RUN).fs

PRIMER_STOCK := build/primer-stock
PRIMER_STOCK_OUTPUT := build/primer-stock-splash
PRIMER_FLASH_RTL := $(PRIMER_STOCK)/flash_payload.sv
PRIMER_STOCK_TEST := $(PRIMER_STOCK)/test$(PRIMER_STOCK_VARIANT)
PRIMER_QUERY ?= apple
PRIMER_RESULT_ROW ?= 2
PRIMER_UI_DIR ?= $(PRIMER_STOCK)
export PRIMER_QUERY PRIMER_RESULT_ROW
PRIMER_GOWIN_RUN ?= build/primer-stock-gowin$(PRIMER_STOCK_VARIANT)
PRIMER_DDR3_FS ?= build/primer-stock-ddr3$(PRIMER_STOCK_VARIANT).fs

$(PRIMER_STOCK): | build
	mkdir -p $@

$(PRIMER_STOCK)/boot.elf: $(PRIMER)/boot.c Makefile | $(PRIMER_STOCK)
	$(CROSS_COMPILE)gcc -Os -mc33pe -ffreestanding -fno-delete-null-pointer-checks -nostdlib \
		-Wl,-Ttext,0xc00400,-e,_start -o $@ $<

$(PRIMER_STOCK)/boot.bin: $(PRIMER_STOCK)/boot.elf
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

$(PRIMER_STOCK)/boot.hex: $(PRIMER_STOCK)/boot.bin
	$(PYTHON) -c 'from pathlib import Path; p = Path("$<").read_bytes(); assert 0 < len(p) <= 1024; p = p.ljust(1024, bytes(1)); print("\n".join(p[i:i+4][::-1].hex() for i in range(0, len(p), 4)))' > $@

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

$(PRIMER_STOCK_OUTPUT).json: $(PRIMER_RTL) $(DECODE) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	$(YOSYS) -Q -p 'read_verilog -sv -defer -Ibuild $(PRIMER_RTL) $(PRIMER_FLASH_RTL); hierarchy -top $(PRIMER_TOP) -chparam STOCK_BOOT 1; synth_gowin -top $(PRIMER_TOP) -family gw2a -json $@'

$(PRIMER_STOCK_OUTPUT)-routed.json: $(PRIMER_STOCK_OUTPUT).json $(PRIMER)/primer.cst
	$(NEXTPNR) $(NEXTPNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(PRIMER)/primer.cst \
		--freq 27 --json $< --write $@ --report $(PRIMER_STOCK_OUTPUT)-timing.json

$(PRIMER_STOCK_OUTPUT).fs: $(PRIMER_STOCK_OUTPUT)-routed.json Makefile
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<

primer-stock: $(PRIMER_STOCK_OUTPUT).fs

primer-stock-ddr3: $(DECODE) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	@test -n "$(GOWIN_DDR3_EXAMPLE)" || { printf '%s\n' 'Set GOWIN_DDR3_EXAMPLE to Sipeed’s Lite-bottom_test_project/test_board directory.' >&2; exit 2; }
	@test -f "$(GOWIN_DDR3_EXAMPLE)/src/ddr3.cst" || { printf '%s\n' 'Sipeed DDR3 pinout is missing.' >&2; exit 2; }
	mkdir -p "$(PRIMER_GOWIN_RUN)"
	cat $(PRIMER)/primer.cst $(PRIMER)/touch.cst $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst > "$(PRIMER_GOWIN_RUN)/primer-stock-ddr3.cst"
	awk '/^IO_(LOC|PORT) "ddr_/' "$(GOWIN_DDR3_EXAMPLE)/src/ddr3.cst" >> "$(PRIMER_GOWIN_RUN)/primer-stock-ddr3.cst"
	sed -e 's/parameter SD_DMA = 1/parameter SD_DMA = $(PRIMER_SD_DMA)/' \
		-e 's/parameter integer CACHE_INDEX_BITS = 10/parameter integer CACHE_INDEX_BITS = $(PRIMER_CACHE_INDEX_BITS)/' \
		$(PRIMER)/ddr3_top.sv > "$(PRIMER_GOWIN_RUN)/ddr3_top.sv"
	ln -sfn "$(CURDIR)/build" "$(PRIMER_GOWIN_RUN)/build"
	vendor_src=$$(realpath "$(GOWIN_DDR3_EXAMPLE)/src") && cd "$(PRIMER_GOWIN_RUN)" && \
		PRIMER_DDR3_VENDOR="$$vendor_src" \
		PRIMER_DDR3_SOURCE="$(CURDIR)" PRIMER_DDR3_RTL="$(PRIMER_STOCK_RTL)" \
		"$(GW_SH)" "$(CURDIR)/$(PRIMER)/ddr3.tcl"
	install -m 644 "$(PRIMER_GOWIN_RUN)/impl/pnr/primer-stock-ddr3.fs" "$(PRIMER_DDR3_FS)"

$(PRIMER_STOCK_TEST): $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER_STOCK)/flash.stamp $(DECODE) $(PRIMER)/stock_test.cpp \
		boards/board_test.h $(EMU_OBJS) Makefile | $(PRIMER_STOCK)
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(PRIMER_STOCK)/verilated$(PRIMER_STOCK_VARIANT) \
		--top-module wikireader_primer20k_stock_soc \
		-GCACHE_INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) -GSD_DMA=$(PRIMER_SD_DMA) -Ibuild -O3 \
		-CFLAGS "-I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(EMU_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(PRIMER_STOCK_RTL) $(abspath $(PRIMER)/stock_test.cpp)

primer-stock-test: $(PRIMER_STOCK_TEST) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	$(PRIMER_STOCK_TEST) "$(CARD)" $(PRIMER_STOCK)/splash$(PRIMER_STOCK_VARIANT).pgm

primer-stock-ui-test: UI_TEST = $(PRIMER_STOCK_TEST)
primer-stock-ui-test: $(PRIMER_STOCK_TEST)
primer-stock-ui-test primer-stock-open-ddr3-ui-test: build/wremu-reference $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	mkdir -p "$(PRIMER_UI_DIR)/reference-keyboard" "$(PRIMER_UI_DIR)/reference-search" "$(PRIMER_UI_DIR)/reference-article"
	@set -eu; flash_path=$$(realpath "$(FLASH)"); card_path=$$(realpath "$(CARD)"); \
		query="$$PRIMER_QUERY"; row="$$PRIMER_RESULT_ROW"; \
		case "$$row" in [1-5]) ;; *) printf '%s\n' 'PRIMER_RESULT_ROW must be from 1 through 5' >&2; exit 2 ;; esac; \
		tap=$$((180000000 + 6000000 * $${#query} + 16000000)); \
		if [ "$$tap" -lt 260000000 ]; then tap=260000000; fi; \
		(cd "$(PRIMER_UI_DIR)/reference-keyboard" && "$(CURDIR)/build/wremu-reference" -V \
		-e "$$flash_path" -c "$$card_path" -n 100000000 > run.log 2>&1); \
		(cd "$(PRIMER_UI_DIR)/reference-search" && "$(CURDIR)/build/wremu-reference" -V \
		-e "$$flash_path" -c "$$card_path" -n "$$((tap - 10000000))" -K "180000000,$$query" > run.log 2>&1); \
		(cd "$(PRIMER_UI_DIR)/reference-article" && "$(CURDIR)/build/wremu-reference" -V \
		-e "$$flash_path" -c "$$card_path" -n "$$((tap + 120000000))" -K "180000000,$$query" \
		-T "30,$$((23 + 19 * row)),$$tap" > run.log 2>&1)
	$(UI_TEST) --query "$$PRIMER_QUERY" --result-row "$$PRIMER_RESULT_ROW" \
		"$(CARD)" "$(PRIMER_UI_DIR)/ui$(PRIMER_STOCK_VARIANT).pgm" \
		"$(PRIMER_UI_DIR)/reference-keyboard/screen.pgm" "$(PRIMER_UI_DIR)/reference-search/screen.pgm" \
		"$(PRIMER_UI_DIR)/reference-article/screen.pgm"

PRIMER_CACHE_TEST := build/primer-ddr3-test$(if $(filter-out 10,$(PRIMER_CACHE_INDEX_BITS)),-cache$(PRIMER_CACHE_INDEX_BITS)).vvp
SYNC_CACHE_TEST := $(PRIMER_CACHE_TEST:.vvp=-sync.vvp)
DATA_CACHE_TEST := $(PRIMER_CACHE_TEST:.vvp=-data.vvp)
STREAM_CACHE_TEST := $(PRIMER_CACHE_TEST:.vvp=-stream.vvp)
SPLIT_CACHE_TEST := $(PRIMER_CACHE_TEST:.vvp=-split.vvp)
$(PRIMER_CACHE_TEST): $(PRIMER)/ddr3_cache.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -Pprimer_ddr3_test.INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) -o $@ $^

$(SYNC_CACHE_TEST): $(PRIMER)/ddr3_cache.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -Pprimer_ddr3_test.INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) \
		-Pprimer_ddr3_test.SAME_CLOCK=1 -o $@ $^

$(DATA_CACHE_TEST): $(PRIMER)/ddr3_cache.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -Pprimer_ddr3_test.INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) \
		-Pprimer_ddr3_test.SAME_CLOCK=1 -Pprimer_ddr3_test.DATA_PREFETCH=1 -o $@ $^

$(SPLIT_CACHE_TEST): CACHE_EXTRA := -Pprimer_ddr3_test.EXTRA_READ_PORT=1
ifeq ($(PRIMER_CACHE_INDEX_BITS),13)
ASSOC_CACHE_TEST := $(PRIMER_CACHE_TEST:.vvp=-assoc.vvp)
$(ASSOC_CACHE_TEST): CACHE_EXTRA := -Pprimer_ddr3_test.EXTRA_READ_PORT=1 -Pprimer_ddr3_test.ASSOCIATIVE_FETCH=1
endif
$(STREAM_CACHE_TEST) $(SPLIT_CACHE_TEST) $(ASSOC_CACHE_TEST): $(PRIMER)/ddr3_cache.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -Pprimer_ddr3_test.INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) \
		-Pprimer_ddr3_test.SAME_CLOCK=1 -Pprimer_ddr3_test.DATA_PREFETCH=1 \
		-Pprimer_ddr3_test.STREAM_BUFFER=1 $(CACHE_EXTRA) -o $@ $^

.PHONY: primer-split-cache-test
primer-split-cache-test: $(SPLIT_CACHE_TEST) $(ASSOC_CACHE_TEST)
	@set -e; for model in $^; do \
		echo "Testing $$model"; $(VVP) $$model +split_tags; $(VVP) $$model; \
	done

primer-ddr3-test: $(PRIMER_CACHE_TEST) $(SYNC_CACHE_TEST) $(DATA_CACHE_TEST) $(STREAM_CACHE_TEST) primer-split-cache-test
	$(VVP) $(STREAM_CACHE_TEST)
	$(VVP) $(DATA_CACHE_TEST) +data_prefetch
	$(VVP) $(DATA_CACHE_TEST)
	$(VVP) $< +prefetch_store
	$(VVP) $<
	$(VVP) $(SYNC_CACHE_TEST) +prefetch_store
	$(VVP) $(SYNC_CACHE_TEST)

$(PRIMER_PERF_VVP): $(RTL) $(DECODE) $(PRIMER)/ddr3_cache.sv $(PRIMER)/perf_test.sv
	$(IVERILOG) -g2012 -Ibuild -s primer_perf_test -Pprimer_perf_test.WIDE_FETCH=$(CORE_WIDE_FETCH) -o $@ $(filter %.sv,$^)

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
# PS/2 keyboard and VGA output, booted from FLASH through Grifo against CARD.
OCB := boards/onechipbook12
OCB_BUILD := build/onechipbook12
OCB_RTL := c33_core_mc.sv $(filter-out wikireader_flash.sv,$(BOOT_IO_RTL)) wikireader_lcdc.sv \
	$(SDRAM_SYSTEM_RTL) \
	wikireader_video_rows.sv $(OCB)/epcs_flash.sv $(OCB)/vga_1024x768.sv $(OCB)/keyboard.sv $(OCB)/lane_ram.sv $(OCB)/system.sv
OCB_TEST := $(OCB_BUILD)/test

$(OCB_BUILD): | build
	mkdir -p $@

$(OCB_BUILD)/epcs-boot.hex: FORCE | $(OCB_BUILD)
	$(PYTHON) -c 'import sys; d = open(sys.argv[1], "rb").read(); assert len(d) == 65536; print("\n".join(f"{b:02x}" for b in d))' "$(FLASH)" > $@.tmp
	@if ! cmp -s $@.tmp $@; then mv $@.tmp $@; else rm $@.tmp; fi

$(OCB_TEST): $(OCB_RTL) $(OCB)/sim/cyclone_asmiblock.sv $(OCB)/system_test.cpp boards/board_test.h $(DECODE) $(EMU_OBJS) Makefile | $(OCB_BUILD)
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(OCB_BUILD)/verilated \
		--top-module onechipbook12_system -Ibuild -O3 \
		-CFLAGS "-I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(EMU_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(OCB_RTL) $(OCB)/sim/cyclone_asmiblock.sv $(abspath $(OCB)/system_test.cpp)

onechipbook12-test: $(OCB_TEST) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(OCB_BUILD)/epcs-boot.hex
	$(OCB_TEST) $(OCB_TEST_FLAGS) "$(CARD)" $(OCB_BUILD)/guest.pgm $(OCB_BUILD)/screen.pgm

build/onechipbook12-keyboard-test.vvp: $(OCB)/keyboard_test.sv $(OCB)/keyboard.sv wikireader_ctp.sv wikireader_ps2_port.sv | build
	$(IVERILOG) -g2012 -Wall -Wno-timescale -s onechipbook12_keyboard_test -o $@ $^

onechipbook12-keyboard-test: build/onechipbook12-keyboard-test.vvp
	$(VVP) $<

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
