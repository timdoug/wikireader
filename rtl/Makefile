PYTHON   ?= python3
IVERILOG ?= iverilog
VVP      ?= vvp
YOSYS    ?= yosys
VERILATOR ?= verilator
VERILATOR_JOBS ?= 4
NEXTPNR  ?= nextpnr-himbaechel
NEXTPNR_FLAGS ?= --router router2 --threads 4
GOWIN_PACK ?= gowin_pack
GW_SH ?= gw_sh
CROSS_COMPILE ?= c33-epson-elf-
CFLAGS   ?= -O2 -Wall -Wextra

EMU := ../emulator
EMU_MODULES := c33 frontend mem elf uart sdcard periph lcd display touch timer wdt \
	itc cmu port eeprom sdramc dma model
EMU_OBJS := $(addprefix build/sim/,$(addsuffix .o,$(EMU_MODULES)))
SDL_CFLAGS = $(shell pkg-config --cflags sdl2)
SDL_LIBS = $(shell pkg-config --libs sdl2)
RTL := c33_core.sv
SYSTEM_RTL := $(RTL) wikireader_lcdc.sv system_sim.sv
PRIMER := boards/tang_primer_20k
PRIMER_TOP := wikireader_primer20k
BOOT_IO_RTL := wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
	wikireader_spi.sv wikireader_flash.sv wikireader_timer16.sv wikireader_itc.sv
PRIMER_RTL := $(RTL) $(BOOT_IO_RTL) wikireader_lcdc.sv $(PRIMER)/top.sv $(PRIMER)/panel_480x272.sv
PRIMER_TOUCH_RTL := $(PRIMER)/i2c_byte.sv $(PRIMER)/gt911.sv $(PRIMER)/touch_input.sv
PRIMER_STOCK_RTL = $(PRIMER_RTL) $(PRIMER_FLASH_RTL) $(PRIMER_TOUCH_RTL) $(PRIMER)/ddr3_bridge.sv $(PRIMER)/stock_soc.sv
PRIMER_PART := GW2A-LV18PG256C8/I7
PRIMER_FAMILY := GW2A-18C
PRIMER_RUN ?= build/primer-display
DECODE := build/c33_decode.svh
TABLES := $(EMU)/c33_forms.h $(EMU)/c33_pe_valid.h
ORACLE := $(EMU)/src/c33.c $(EMU)/src/frontend.c $(EMU)/src/model.c
ORACLE_HEADERS := $(wildcard $(EMU)/src/*.h) $(TABLES) $(EMU)/c33_syscalls.h

.DELETE_ON_ERROR:
.PHONY: all test test-compiled system-sim test-stock primer-display primer-display-test primer-stock primer-stock-test primer-stock-ui-test primer-stock-ddr3 primer-ddr3-test primer-runtime-test primer-touch-test FORCE synth clean

all: test

build:
	mkdir -p $@

$(DECODE): gen_decode.py $(TABLES) | build
	$(PYTHON) gen_decode.py $(EMU) > $@

build/reference: reference.c $(ORACLE) $(ORACLE_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ reference.c $(ORACLE) $(LDFLAGS)

build/c33_test.vvp: $(RTL) c33_test.sv $(DECODE)
	$(IVERILOG) -g2012 -Wall -Ibuild -s c33_test -o $@ $(RTL) c33_test.sv

test: build/reference build/c33_test.vvp
	build/reference build/ram.bin > build/trace.txt
	$(VVP) build/c33_test.vvp +no_wait
	$(VVP) build/c33_test.vvp

build/smoke.elf: smoke.c Makefile | build
	$(CROSS_COMPILE)gcc -O2 -mc33pe -ffreestanding -nostdlib \
		-Wl,-Ttext,0x400,-e,_start -o $@ $<

build/smoke.bin: build/smoke.elf
	$(CROSS_COMPILE)objcopy -O binary -j .text $< $@

test-compiled: build/reference build/c33_test.vvp build/smoke.bin
	build/reference build/compiled-ram.bin build/smoke.bin > build/compiled-trace.txt
	$(VVP) build/c33_test.vvp +image=build/compiled-ram.bin +trace=build/compiled-trace.txt

build/sim:
	mkdir -p $@

build/sim/%.o: $(EMU)/src/%.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP -c $< -o $@

build/sim/main.o: $(EMU)/src/main.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP \
		-Dc33_step=c33_rtl_step -Dc33_reset=c33_rtl_reset -Dlcd_write_pgm=c33_rtl_lcd_write_pgm -c $< -o $@

build/sim/main-ref.o: $(EMU)/src/main.c Makefile | build/sim
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter $(SDL_CFLAGS) -MMD -MP -c $< -o $@

-include $(EMU_OBJS:.o=.d) build/sim/main.d build/sim/main-ref.d

build/wremu-reference: build/sim/main-ref.o $(EMU_OBJS)
	$(CC) -o $@ $^ $(SDL_LIBS) $(LDFLAGS)

system-sim: build/wremu-rtl

build/wremu-rtl: $(SYSTEM_RTL) $(DECODE) system_sim.cpp build/sim/main.o $(EMU_OBJS) Makefile
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir build/verilated \
		--top-module wikireader_sim --prefix Vc33RTL -Ibuild \
		-CFLAGS "-I$(abspath $(EMU)/src)" \
		-LDFLAGS "$(abspath build/sim/main.o $(EMU_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(SYSTEM_RTL) $(abspath system_sim.cpp)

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
	cat $(PRIMER)/primer.cst $(PRIMER)/touch.cst > build/primer-stock-ddr3.cst
	awk '/^IO_(LOC|PORT) "ddr_/' "$(GOWIN_DDR3_EXAMPLE)/src/ddr3.cst" >> build/primer-stock-ddr3.cst
	mkdir -p build/primer-stock-gowin
	ln -sfn .. build/primer-stock-gowin/build
	vendor_src=$$(realpath "$(GOWIN_DDR3_EXAMPLE)/src") && cd build/primer-stock-gowin && \
		PRIMER_DDR3_VENDOR="$$vendor_src" \
		PRIMER_DDR3_SOURCE="$(CURDIR)" PRIMER_DDR3_RTL="$(PRIMER_STOCK_RTL) $(PRIMER)/ddr3_top.sv" \
		"$(GW_SH)" "$(CURDIR)/$(PRIMER)/ddr3.tcl"
	cp build/primer-stock-gowin/impl/pnr/primer-stock-ddr3.fs build/primer-stock-ddr3.fs

$(PRIMER_STOCK)/test: $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER_STOCK)/flash.stamp $(DECODE) $(PRIMER)/stock_test.cpp $(EMU_OBJS) Makefile | $(PRIMER_STOCK)
	rm -f $@
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(PRIMER_STOCK)/verilated \
		--top-module wikireader_primer20k_stock_soc -Ibuild \
		-CFLAGS "-I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(EMU_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(PRIMER_STOCK_RTL) $(abspath $(PRIMER)/stock_test.cpp)

primer-stock-test: $(PRIMER_STOCK)/test $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	$(PRIMER_STOCK)/test "$(CARD)" $(PRIMER_STOCK)/splash.pgm

primer-stock-ui-test: build/wremu-reference $(PRIMER_STOCK)/test $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp
	mkdir -p $(PRIMER_STOCK)/reference-keyboard $(PRIMER_STOCK)/reference-apple
	flash_path=$$(realpath "$(FLASH)") && card_path=$$(realpath "$(CARD)") && \
		cd $(PRIMER_STOCK)/reference-keyboard && "$(CURDIR)/build/wremu-reference" -V \
		-e "$$flash_path" -c "$$card_path" -n 100000000 > run.log 2>&1
	flash_path=$$(realpath "$(FLASH)") && card_path=$$(realpath "$(CARD)") && \
		cd $(PRIMER_STOCK)/reference-apple && "$(CURDIR)/build/wremu-reference" -V \
		-e "$$flash_path" -c "$$card_path" -n 250000000 -K 180000000,apple > run.log 2>&1
	$(PRIMER_STOCK)/test "$(CARD)" $(PRIMER_STOCK)/ui.pgm \
		$(PRIMER_STOCK)/reference-keyboard/screen.pgm $(PRIMER_STOCK)/reference-apple/screen.pgm

build/primer-ddr3-test.vvp: $(PRIMER)/ddr3_bridge.sv $(PRIMER)/ddr3_test.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_ddr3_test -o $@ $^

primer-ddr3-test: build/primer-ddr3-test.vvp
	$(VVP) $<

build/primer-runtime-test.vvp: $(PRIMER)/runtime_test.sv wikireader_timer16.sv wikireader_itc.sv wikireader_console.sv wikireader_gpio.sv | build
	$(IVERILOG) -g2012 -Wall -s primer_runtime_test -o $@ $^

primer-runtime-test: build/primer-runtime-test.vvp
	$(VVP) $<

build/primer-touch-test.vvp: $(PRIMER)/touch_test.sv $(PRIMER_TOUCH_RTL) | build
	$(IVERILOG) -g2012 -Wall -s primer_touch_test -o $@ $^

primer-touch-test: build/primer-touch-test.vvp
	$(VVP) $<

synth: $(DECODE)
	$(YOSYS) -Q -p 'read_verilog -sv -Ibuild $(RTL); synth -top c33_core -noabc; check -assert; stat'

clean:
	rm -rf build
