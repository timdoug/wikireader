# DLL-off DDR3 build using the source controller and Apicula packer.
# The CPU and HDMI pixels run at 64.8 MHz and the memory at 97.875 MHz.
OPEN_DDR3_BUILD := build/primer-open-ddr3$(PRIMER_STOCK_VARIANT)
OPEN_DDR3_PNR_FLAGS ?= --router router1 --seed 3 --placer-heap-timingweight 25
OPEN_DDR3_SRC := build/open-ddr3-src
OPEN_DDR3_CTRL := $(addprefix $(OPEN_DDR3_SRC)/rtl/,ddr3/ddr3_cfg.v ddr3/ddr3_fsm.v ddr3/ddr3_ddl.v misc/shift_register.v)
OPEN_DDR3_PHY := $(addprefix $(OPEN_DDR3_SRC)/rtl/arch/,gw2a_ddr3_phy.v gw2a_ddr_iob.v)
OPEN_DDR3_RTL := $(OPEN_DDR3_CTRL) $(OPEN_DDR3_PHY) $(OPEN_DDR3_SRC)/rtl/arch/gw2a_rpll.v
OPEN_DDR3_TOP := wikireader_primer20k_ddr3
APICULA_PYTHON ?= tabbypy3

$(OPEN_DDR3_SRC)/.prepared: $(PRIMER)/ddr3-lite-dock.patch $(PRIMER)/prepare-open-ddr3.sh
	$(PRIMER)/prepare-open-ddr3.sh "$(OPEN_DDR3_SOURCE)" "$(OPEN_DDR3_SRC)"
	touch $@

$(OPEN_DDR3_BUILD):
	mkdir -p $@

# The primer_late cells mark signals that reach the mapper late. They stay
# in the netlist through LUT mapping and are replaced with wires before
# the cells are legalized. Use native LUT4s for this design. Wider LUTs
# cost more LUT4 sites and multiplexers even after packing.
$(OPEN_DDR3_BUILD)/synth.json: $(OPEN_DDR3_SRC)/.prepared $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_top.sv $(PRIMER)/late_lib.v $(PRIMER)/late_unmap.v $(DECODE) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	$(YOSYS) -Q -l $(OPEN_DDR3_BUILD)/synth.log -p 'read_verilog -sv -defer -DPRIMER_OPEN_DDR3 -DPRIMER_LATE_HINTS $(if $(filter 1,$(PRIMER_ETHERNET)),-DPRIMER_ETHERNET) -Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 $(OPEN_DDR3_RTL) $(PRIMER_STOCK_RTL) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_top.sv; read_verilog -lib +/gowin/cells_sim.v; read_verilog -specify -lib $(PRIMER)/late_lib.v; hierarchy -top $(OPEN_DDR3_TOP) -chparam CACHE_INDEX_BITS $(PRIMER_CACHE_INDEX_BITS) -chparam SD_DMA $(PRIMER_SD_DMA); synth_gowin -top $(OPEN_DDR3_TOP) -family gw2a -nowidelut -run :map_cells; techmap -map $(PRIMER)/late_unmap.v t:primer_late; clean; synth_gowin -top $(OPEN_DDR3_TOP) -family gw2a -run map_cells: -json $@'

# With the Ethernet MAC, MDC and MDIO take the pins of the touch I2C bus.
$(OPEN_DDR3_BUILD)/pins.cst: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/primer.cst $(PRIMER)/touch.cst $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst $(PRIMER)/ethernet.cst | $(OPEN_DDR3_BUILD)
	cat $(PRIMER)/primer.cst $(PRIMER)/touch.cst $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst > $@
ifeq ($(PRIMER_ETHERNET),1)
	grep -v -e '"touch_sda"' -e '"touch_scl"' $(PRIMER)/touch.cst | cat $(PRIMER)/primer.cst - $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst $(PRIMER)/ethernet.cst > $@
endif
	awk '/^IO_.*"ddr_/{gsub("ddr_rst_n", "ddr_reset_n"); print}' $(OPEN_DDR3_SRC)/synth/gowin-ddr3-test/gowin-ddr3-test.cst >> $@

# The RMII reference clock of the PHY is constrained with the MAC.
$(OPEN_DDR3_BUILD)/clocks.sdc: $(PRIMER)/open_ddr3.sdc $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	cp $< $@
ifeq ($(PRIMER_ETHERNET),1)
	echo 'create_clock -period 20.000 [get_nets eth_ref_clk]' >> $@
endif

OPEN_DDR3_PNR_INPUTS := $(OPEN_DDR3_BUILD)/synth.json $(OPEN_DDR3_BUILD)/pins.cst $(OPEN_DDR3_BUILD)/clocks.sdc
OPEN_DDR3_PNR = $(NEXTPNR) $(OPEN_DDR3_PNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) \
	--vopt cst=$(OPEN_DDR3_BUILD)/pins.cst --sdc $(OPEN_DDR3_BUILD)/clocks.sdc --json $(OPEN_DDR3_BUILD)/synth.json

# Count packed resources, including carry chains, without placing or routing.
.PHONY: primer-open-ddr3-util
primer-open-ddr3-util: $(OPEN_DDR3_PNR_INPUTS)
	$(OPEN_DDR3_PNR) --pack-only

$(OPEN_DDR3_BUILD)/routed.json: $(OPEN_DDR3_PNR_INPUTS)
	$(OPEN_DDR3_PNR) --write $@ --log $(OPEN_DDR3_BUILD)/route.log --report $(OPEN_DDR3_BUILD)/timing.json

$(OPEN_DDR3_BUILD)/wikireader.fs: $(OPEN_DDR3_BUILD)/routed.json $(PRIMER)/ddr3_fuses.py $(PRIMER)/apicula-sstl15.patch
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<
	cd $(OPEN_DDR3_BUILD) && $(APICULA_PYTHON) $(abspath $(PRIMER)/ddr3_fuses.py) wikireader wikireader.fs

.PHONY: primer-stock-open-ddr3
primer-stock-open-ddr3: $(OPEN_DDR3_BUILD)/wikireader.fs

# With the MAC, the simulated PHY carries frames to the user-mode network
# of wremu.
OPEN_DDR3_TEST_OBJS := $(if $(filter 1,$(PRIMER_ETHERNET)),$(filter-out build/sim/ethernet.o,$(EMU_OBJS)) build/sim/ethernet-slirp.o,$(EMU_OBJS))
OPEN_DDR3_TEST_FLAGS := $(if $(filter 1,$(PRIMER_ETHERNET)),-DPRIMER_ETHERNET_SIM)
OPEN_DDR3_TEST_LIBS = $(if $(filter 1,$(PRIMER_ETHERNET)),$(SLIRP_LIBS))

$(OPEN_DDR3_BUILD)/test: $(OPEN_DDR3_SRC)/.prepared $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER_STOCK)/flash.stamp $(DECODE) $(PRIMER)/open_ddr3.sv $(PRIMER)/stock_test.cpp boards/board_test.h $(OPEN_DDR3_TEST_OBJS) Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(OPEN_DDR3_BUILD)/verilated \
		--top-module wikireader_primer20k_stock_soc -DPRIMER_OPEN_DDR3_SIM -DSYNTHESIS --timescale 1ns/100ps -Wno-fatal \
		-GCACHE_INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) -GSD_DMA=$(PRIMER_SD_DMA) -Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 -O3 \
		-GRAM_BITS=27 -GCLOCK_HZ=60000000 -GPANEL_DIV=6 -GETHERNET=$(PRIMER_ETHERNET) \
		-CFLAGS "-DPRIMER_OPEN_DDR3_SIM $(OPEN_DDR3_TEST_FLAGS) -I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(OPEN_DDR3_TEST_OBJS)) $(SDL_LIBS) $(OPEN_DDR3_TEST_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(PRIMER_STOCK_RTL) $(PRIMER)/open_ddr3.sv $(OPEN_DDR3_CTRL) $(abspath $(PRIMER)/stock_test.cpp)

.PHONY: primer-stock-open-ddr3-test
primer-stock-open-ddr3-test: $(OPEN_DDR3_BUILD)/test $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex
	$(OPEN_DDR3_BUILD)/test "$(CARD)" $(OPEN_DDR3_BUILD)/splash.pgm

.PHONY: primer-stock-open-ddr3-ui-test
primer-stock-open-ddr3-ui-test: UI_TEST = $(OPEN_DDR3_BUILD)/test
primer-stock-open-ddr3-ui-test: PRIMER_UI_DIR = $(OPEN_DDR3_BUILD)
primer-stock-open-ddr3-ui-test: $(OPEN_DDR3_BUILD)/test

$(OPEN_DDR3_BUILD)/controller-test.vvp: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/open_ddr3.sv $(PRIMER)/open_ddr3_test.sv | $(OPEN_DDR3_BUILD)
	$(IVERILOG) -g2012 -DSYNTHESIS -I$(OPEN_DDR3_SRC)/rtl/ddr3 -s primer_open_ddr3_test \
		-o $@ $(filter %.sv,$^) $(OPEN_DDR3_CTRL)

$(OPEN_DDR3_BUILD)/pins-test.vvp: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/open_ddr3.sv $(PRIMER)/open_ddr3_pins_test.sv | $(OPEN_DDR3_BUILD)
	$(IVERILOG) -g2012 -DSYNTHESIS -I$(OPEN_DDR3_SRC)/rtl/ddr3 -s primer_open_ddr3_pins_test \
		-o $@ $(filter %.sv,$^) \
		$(OPEN_DDR3_CTRL) $(OPEN_DDR3_PHY) $(OPEN_DDR3_SRC)/bench/arch/gw2a_prim_sim.v

.PHONY: primer-open-ddr3-memory-test
primer-open-ddr3-memory-test: $(OPEN_DDR3_BUILD)/controller-test.vvp $(OPEN_DDR3_BUILD)/pins-test.vvp
	$(VVP) $(OPEN_DDR3_BUILD)/controller-test.vvp
	@for delay in 2 6 9; do \
		$(VVP) $(OPEN_DDR3_BUILD)/pins-test.vvp +read_delay=$$delay || exit 1; \
	done

# Bench test of the DDR3 controller, PHY and pins on the Dock, reporting
# over the USB serial port. See ddr3_bench.sv.
OPEN_DDR3_BENCH := build/primer-ddr3-bench

$(OPEN_DDR3_BENCH):
	mkdir -p $@

$(OPEN_DDR3_BENCH)/synth.json: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_bench.sv Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BENCH)
	$(YOSYS) -Q -l $(OPEN_DDR3_BENCH)/synth.log -p 'read_verilog -sv -I$(OPEN_DDR3_SRC)/rtl/ddr3 $(OPEN_DDR3_RTL) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_bench.sv; synth_gowin -top primer_ddr3_bench -family gw2a -json $@'

$(OPEN_DDR3_BENCH)/pins.cst: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/primer.cst | $(OPEN_DDR3_BENCH)
	grep -E '"(clk|reset_n|led_n\[[01]\]|uart_tx)"' $(PRIMER)/primer.cst > $@
	awk '/^IO_.*"ddr_/{gsub("ddr_rst_n", "ddr_reset_n"); print}' $(OPEN_DDR3_SRC)/synth/gowin-ddr3-test/gowin-ddr3-test.cst >> $@

$(OPEN_DDR3_BENCH)/routed.json: $(OPEN_DDR3_BENCH)/synth.json $(OPEN_DDR3_BENCH)/pins.cst $(PRIMER)/ddr3_bench.sdc
	$(NEXTPNR) $(OPEN_DDR3_PNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(OPEN_DDR3_BENCH)/pins.cst --sdc $(word 3,$^) --json $< --write $@ --log $(OPEN_DDR3_BENCH)/route.log --report $(OPEN_DDR3_BENCH)/timing.json

$(OPEN_DDR3_BENCH)/ddr3-bench.fs: $(OPEN_DDR3_BENCH)/routed.json $(PRIMER)/ddr3_fuses.py $(PRIMER)/apicula-sstl15.patch
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<
	cd $(OPEN_DDR3_BENCH) && $(APICULA_PYTHON) $(abspath $(PRIMER)/ddr3_fuses.py) bench ddr3-bench.fs

.PHONY: primer-ddr3-bench
primer-ddr3-bench: $(OPEN_DDR3_BENCH)/ddr3-bench.fs

$(OPEN_DDR3_BENCH)/test.vvp: $(PRIMER)/ddr3_bench.sv $(PRIMER)/ddr3_bench_test.sv | $(OPEN_DDR3_BENCH)
	$(IVERILOG) -g2012 -DPRIMER_DDR3_BENCH_SIM -s primer_ddr3_bench_test -o $@ $^

.PHONY: primer-ddr3-bench-test
primer-ddr3-bench-test: $(OPEN_DDR3_BENCH)/test.vvp
	$(VVP) -n $<
	$(VVP) -n $< +stall

.PHONY: primer-ram-size-test
primer-ram-size-test: $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp $(DECODE)
	@for bits in 25 27; do \
		$(IVERILOG) -g2012 -Ibuild -s primer_ram_size_test -Pprimer_ram_size_test.RAM_BITS=$$bits \
			-o build/primer-ram-size.vvp $(PRIMER_STOCK_RTL) $(PRIMER)/ram_size_test.sv && \
		$(VVP) -n build/primer-ram-size.vvp || exit 1; \
	done
