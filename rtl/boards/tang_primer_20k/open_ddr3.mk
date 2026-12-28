# DLL-off DDR3 build using the source controller and Apicula packer.
# The CPU and HDMI pixels run at 64.8 MHz and the memory at 97.875 MHz.
OPEN_DDR3_BUILD := build/primer-open-ddr3
OPEN_DDR3_PNR_FLAGS ?= --router router1 --seed 5 --placer-heap-timingweight 25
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
	$(YOSYS) -Q -l $(OPEN_DDR3_BUILD)/synth.log -p 'read_verilog -sv -defer -DPRIMER_LATE_HINTS -Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 $(OPEN_DDR3_RTL) $(PRIMER_STOCK_RTL) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_top.sv; read_verilog -lib +/gowin/cells_sim.v; read_verilog -specify -lib $(PRIMER)/late_lib.v; hierarchy -top $(OPEN_DDR3_TOP); synth_gowin -top $(OPEN_DDR3_TOP) -family gw2a -nowidelut -run :map_cells; techmap -map $(PRIMER)/late_unmap.v t:primer_late; clean; synth_gowin -top $(OPEN_DDR3_TOP) -family gw2a -run map_cells: -json $@'

$(OPEN_DDR3_BUILD)/pins.cst: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/primer.cst $(PRIMER)/touch.cst $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst $(PRIMER)/ethernet.cst | $(OPEN_DDR3_BUILD)
	cat $(PRIMER)/primer.cst $(PRIMER)/touch.cst $(PRIMER)/hdmi.cst $(PRIMER)/usb.cst $(PRIMER)/ethernet.cst > $@
	awk '/^IO_.*"ddr_/{gsub("ddr_rst_n", "ddr_reset_n"); print}' $(OPEN_DDR3_SRC)/synth/gowin-ddr3-test/gowin-ddr3-test.cst >> $@

OPEN_DDR3_PNR_INPUTS := $(OPEN_DDR3_BUILD)/synth.json $(OPEN_DDR3_BUILD)/pins.cst $(PRIMER)/open_ddr3.sdc
OPEN_DDR3_PNR = $(NEXTPNR) $(OPEN_DDR3_PNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) \
	--vopt cst=$(OPEN_DDR3_BUILD)/pins.cst --sdc $(PRIMER)/open_ddr3.sdc --json $(OPEN_DDR3_BUILD)/synth.json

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

# The simulated PHY carries frames to the user-mode network of wremu.
$(OPEN_DDR3_BUILD)/test: $(OPEN_DDR3_SRC)/.prepared $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER_STOCK)/flash.stamp $(DECODE) $(PRIMER)/open_ddr3.sv $(PRIMER)/stock_test.cpp boards/board_test.h $(PRIMER_TEST_OBJS) Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(OPEN_DDR3_BUILD)/verilated \
		--top-module wikireader_primer20k_stock_soc -DPRIMER_OPEN_DDR3_SIM -DSYNTHESIS --timescale 1ns/100ps -Wno-fatal \
		-Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 -O3 \
		-GRAM_BITS=27 -GCLOCK_HZ=60000000 -GPANEL_DIV=6 -GETHERNET=1 \
		-CFLAGS "-I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(PRIMER_TEST_OBJS)) $(SDL_LIBS) $(SLIRP_LIBS) $(LDFLAGS)" \
		-o $(abspath $@) $(PRIMER_STOCK_RTL) $(PRIMER)/open_ddr3.sv $(OPEN_DDR3_CTRL) $(abspath $(PRIMER)/stock_test.cpp)

.PHONY: primer-stock-open-ddr3-test
primer-stock-open-ddr3-test: $(OPEN_DDR3_BUILD)/test $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex
	$(OPEN_DDR3_BUILD)/test "$(CARD)" $(OPEN_DDR3_BUILD)/splash.pgm

PRIMER_QUERY ?= apple
PRIMER_RESULT_ROW ?= 2
export PRIMER_QUERY PRIMER_RESULT_ROW
PRIMER_UI_DIR ?= $(OPEN_DDR3_BUILD)

.PHONY: primer-stock-open-ddr3-ui-test
primer-stock-open-ddr3-ui-test: $(OPEN_DDR3_BUILD)/test build/wremu-reference $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex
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
	$(OPEN_DDR3_BUILD)/test --query "$$PRIMER_QUERY" --result-row "$$PRIMER_RESULT_ROW" \
		"$(CARD)" "$(PRIMER_UI_DIR)/ui.pgm" \
		"$(PRIMER_UI_DIR)/reference-keyboard/screen.pgm" "$(PRIMER_UI_DIR)/reference-search/screen.pgm" \
		"$(PRIMER_UI_DIR)/reference-article/screen.pgm"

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
