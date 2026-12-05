# DLL-off DDR3 build using the source controller and Apicula packer.
OPEN_DDR3_FAST ?= 0
OPEN_DDR3_BUILD := build/primer-open-ddr3$(PRIMER_STOCK_VARIANT)$(if $(filter 1,$(OPEN_DDR3_FAST)),-fast)
ifeq ($(OPEN_DDR3_FAST),1)
OPEN_DDR3_PNR_FLAGS ?= --router router1 --seed 4 --placer-heap-timingweight 25
OPEN_DDR3_CPU_PLL := -chparam CPU_MULTIPLY 20 -chparam CPU_DIVIDE 9
OPEN_DDR3_CPU_HZ := 60000000
else ifeq ($(OPEN_DDR3_FAST),0)
OPEN_DDR3_PNR_FLAGS ?= --router router1
OPEN_DDR3_CPU_PLL := -chparam CPU_MULTIPLY 3 -chparam CPU_DIVIDE 2
OPEN_DDR3_CPU_HZ := 40500000
else
$(error OPEN_DDR3_FAST must be 0 or 1)
endif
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

$(OPEN_DDR3_BUILD)/synth.json: $(OPEN_DDR3_SRC)/.prepared $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_top.sv $(DECODE) $(PRIMER_STOCK)/boot.hex $(PRIMER_STOCK)/ram.hex $(PRIMER_STOCK)/flash.stamp Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	$(YOSYS) -Q -l $(OPEN_DDR3_BUILD)/synth.log -p 'read_verilog -sv -defer -DPRIMER_OPEN_DDR3 -Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 $(OPEN_DDR3_RTL) $(PRIMER_STOCK_RTL) $(PRIMER)/open_ddr3.sv $(PRIMER)/ddr3_top.sv; read_verilog -lib +/gowin/cells_sim.v; hierarchy -top $(OPEN_DDR3_TOP) -chparam CACHE_INDEX_BITS $(PRIMER_CACHE_INDEX_BITS) -chparam SD_DMA $(PRIMER_SD_DMA) -chparam OPEN_DDR_FAST $(OPEN_DDR3_FAST) $(OPEN_DDR3_CPU_PLL); synth_gowin -top $(OPEN_DDR3_TOP) -family gw2a -json $@'

$(OPEN_DDR3_BUILD)/pins.cst: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/primer.cst $(PRIMER)/touch.cst | $(OPEN_DDR3_BUILD)
	cat $(PRIMER)/primer.cst $(PRIMER)/touch.cst > $@
	awk '/^IO_.*"ddr_/{gsub("ddr_rst_n", "ddr_reset_n"); print}' $(OPEN_DDR3_SRC)/synth/gowin-ddr3-test/gowin-ddr3-test.cst >> $@

$(OPEN_DDR3_BUILD)/routed.json: $(OPEN_DDR3_BUILD)/synth.json $(OPEN_DDR3_BUILD)/pins.cst $(PRIMER)/open_ddr3$(if $(filter 1,$(OPEN_DDR3_FAST)),_fast).sdc
	$(NEXTPNR) $(OPEN_DDR3_PNR_FLAGS) --device "$(PRIMER_PART)" --vopt family=$(PRIMER_FAMILY) --vopt cst=$(OPEN_DDR3_BUILD)/pins.cst --sdc $(word 3,$^) --json $< --write $@ --log $(OPEN_DDR3_BUILD)/route.log --report $(OPEN_DDR3_BUILD)/timing.json

$(OPEN_DDR3_BUILD)/wikireader.fs: $(OPEN_DDR3_BUILD)/routed.json $(PRIMER)/ddr3_fuses.py $(PRIMER)/apicula-sstl15.patch
	$(GOWIN_PACK) --sspi_as_gpio -d $(PRIMER_FAMILY) -o $@ $<
	cd $(OPEN_DDR3_BUILD) && $(APICULA_PYTHON) $(abspath $(PRIMER)/ddr3_fuses.py) wikireader$(if $(filter 1,$(OPEN_DDR3_FAST)),-fast) wikireader.fs

.PHONY: primer-stock-open-ddr3
primer-stock-open-ddr3: $(OPEN_DDR3_BUILD)/wikireader.fs

$(OPEN_DDR3_BUILD)/test: $(OPEN_DDR3_SRC)/.prepared $(filter-out $(PRIMER_FLASH_RTL),$(PRIMER_STOCK_RTL)) $(PRIMER_STOCK)/flash.stamp $(DECODE) $(PRIMER)/open_ddr3.sv $(PRIMER)/stock_test.cpp $(EMU_OBJS) Makefile $(PRIMER)/open_ddr3.mk | $(OPEN_DDR3_BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(OPEN_DDR3_BUILD)/verilated \
		--top-module wikireader_primer20k_stock_soc -DPRIMER_OPEN_DDR3_SIM -DPRIMER_OPEN_DDR3_FAST=$(OPEN_DDR3_FAST) -DSYNTHESIS --timescale 1ns/100ps -Wno-fatal \
		-GCACHE_INDEX_BITS=$(PRIMER_CACHE_INDEX_BITS) -GSD_DMA=$(PRIMER_SD_DMA) -Ibuild -I$(OPEN_DDR3_SRC)/rtl/ddr3 -O3 \
		-GCLOCK_HZ=$(OPEN_DDR3_CPU_HZ) -GPANEL_DIV=$(if $(filter 1,$(OPEN_DDR3_FAST)),6,4) \
		-CFLAGS "-DPRIMER_OPEN_DDR3_SIM -DPRIMER_OPEN_DDR3_FAST=$(OPEN_DDR3_FAST) -I$(abspath $(EMU)/src)" -LDFLAGS "$(abspath $(EMU_OBJS)) $(SDL_LIBS) $(LDFLAGS)" \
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
		-Pprimer_open_ddr3_test.FAST=$(OPEN_DDR3_FAST) -o $@ $(filter %.sv,$^) $(OPEN_DDR3_CTRL)

$(OPEN_DDR3_BUILD)/pins-test.vvp: $(OPEN_DDR3_SRC)/.prepared $(PRIMER)/open_ddr3.sv $(PRIMER)/open_ddr3_pins_test.sv | $(OPEN_DDR3_BUILD)
	$(IVERILOG) -g2012 -DSYNTHESIS -I$(OPEN_DDR3_SRC)/rtl/ddr3 -s primer_open_ddr3_pins_test \
		-Pprimer_open_ddr3_pins_test.FAST=$(OPEN_DDR3_FAST) -o $@ $(filter %.sv,$^) \
		$(OPEN_DDR3_CTRL) $(OPEN_DDR3_PHY) $(OPEN_DDR3_SRC)/bench/arch/gw2a_prim_sim.v

.PHONY: primer-open-ddr3-memory-test
primer-open-ddr3-memory-test: $(OPEN_DDR3_BUILD)/controller-test.vvp $(OPEN_DDR3_BUILD)/pins-test.vvp
	$(VVP) $(OPEN_DDR3_BUILD)/controller-test.vvp
	@for delay in 2 6 9; do \
		$(VVP) $(OPEN_DDR3_BUILD)/pins-test.vvp +read_delay=$$delay || exit 1; \
	done
