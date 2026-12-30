# KV260 WikiReader: fabric simulation, FPGA build and ARM-side programs.
#
#   make -C kv260 fabric-test CARD=card.img     boot a card in Verilator
#   make -C kv260 rtl-cpu                       wremu-kv260 on the RTL core
#   make -C kv260 linux-test                    the C33 Linux machine in Verilator
#   make -C kv260 test-smp                      the four-core C33 cluster
#   make -C kv260 test-smp-stress               longer cache and DMA tests
#   make -C kv260 fpga                          Vivado build in the VM
#   make -C kv260 fpga-linux                    the C33 Linux machine's build
#
# FLASH is the boot flash image built into the fabric, by default the repo's
# MBR flash from samo-lib/mbr/make-flash.py.

PYTHON ?= python3
VERILATOR ?= verilator
IVERILOG ?= iverilog
VVP ?= vvp
VERILATOR_JOBS ?= 4
CROSS_COMPILE ?= $(abspath ../host-tools/toolchain-c33/work/install/bin)/c33-epson-elf-
# C33ext programs.
C33MMU_BIN ?= $(abspath ../host-tools/toolchain-c33/work/llvm-build/bin)
FLASH ?= $(abspath ../samo-lib/mbr/flash.rom)
LINUX_CORES ?= $(if $(filter test-smp,$(MAKECMDGOALS)),4,1)
SMP_CORES := $(filter 2 4,$(LINUX_CORES))
ifeq ($(LINUX_CORES),4)
LINUX_DEFAULT_HZ := 160000000
LINUX_GUARD_NS := 0.20
# The private caches of the quad: 8192 instruction lines and 8192 data
# lines a CPU, with the lines in UltraRAM, and a 1 MiB second-level cache.
SMP_I_BITS ?= 13
SMP_D_BITS ?= 13
L2_SET_BITS ?= 12
SMP_I_ULTRA ?= 1
SMP_D_ULTRA ?= 1
else ifeq ($(LINUX_CORES),2)
LINUX_DEFAULT_HZ := 120000000
LINUX_GUARD_NS := 0.12
else
LINUX_DEFAULT_HZ := 175000000
LINUX_GUARD_NS := 0.5
endif
# Keep explicit overrides of the common settings. The Linux machine
# otherwise has its own matched Verilator and Vivado defaults.
ifndef LINUX_CLOCK_HZ
LINUX_CLOCK_HZ := $(if $(CLOCK_HZ),$(CLOCK_HZ),$(LINUX_DEFAULT_HZ))
endif
ifndef LINUX_CACHE_INDEX_BITS
LINUX_CACHE_INDEX_BITS := $(if $(CACHE_INDEX_BITS),$(CACHE_INDEX_BITS),13)
endif
SMP_I_BITS ?= 11
SMP_D_BITS ?= 10
L2_SET_BITS ?= 13
SMP_I_ULTRA ?= 0
SMP_D_ULTRA ?= 0
CACHE_INDEX_BITS ?= 12
WIDE_FETCH ?= 0
PIPE_RAM_WRITE ?= 1
SAME_CLOCK ?= 1
CLOCK_HZ ?= 140000000
FPGA_OUT ?= /tmp/kv260-vivado/build
FPGA_LINUX_OUT ?= /tmp/kv260-vivado/c33-linux$(if $(SMP_CORES),-smp$(SMP_CORES))
LINUX_DTB ?= ../linux/artifacts/kv260-mmu/kv260.dtb
LINUX_KERNEL ?= ../linux/artifacts/kv260-mmu/vmlinux
LLVM_PROFDATA ?= $(if $(filter Darwin,$(shell uname -s)),xcrun llvm-profdata,llvm-profdata)
PGO_CXX ?= clang++
fpga: POST_ROUTE_GUARD_NS ?= 0
fpga-linux: POST_ROUTE_GUARD_NS ?= $(LINUX_GUARD_NS)

RTL_DIR := ../rtl
PRIMER := $(RTL_DIR)/boards/tang_primer_20k
BUILD := build
SOC_RTL := c33_core.sv wikireader_boot_io.sv wikireader_console.sv wikireader_gpio.sv \
	wikireader_spi.sv wikireader_flash.sv wikireader_timer16.sv wikireader_itc.sv \
	wikireader_sd_dma.sv wikireader_reg_ram.sv wikireader_lcdc.sv \
	wikireader_fabric.sv boards/tang_primer_20k/panel_480x272.sv \
	build/primer-stock/flash_payload.sv wikireader_ctp.sv boards/tang_primer_20k/i2c_byte.sv \
	boards/tang_primer_20k/gt911.sv boards/tang_primer_20k/touch_input.sv \
	boards/tang_primer_20k/ddr3_cache.sv boards/tang_primer_20k/stock_soc.sv
KV260_RTL := rtl/kv260_sd_card.sv rtl/kv260_l2.sv rtl/kv260_uart.sv rtl/kv260_wikireader.sv
GENERATED := build/c33_decode.svh build/primer-stock/boot.hex build/primer-stock/ram.hex \
	build/primer-stock/flash.stamp
EMU_OBJS := $(addprefix build/sim/,$(addsuffix .o,c33 frontend mem elf uart sdcard periph lcd \
	display touch timer wdt itc cmu port eeprom sdramc dma model))
SDL_LIBS = $(shell pkg-config --libs sdl2)
FABRIC_TEST := $(BUILD)/fabric-test

.PHONY: all generated fabric-test rtl-cpu linux-test test-window test-ram test-rng test-console fpga fpga-linux clean FORCE
all: $(FABRIC_TEST)

$(BUILD):
	mkdir -p $@

# The reset ROM, the empty internal RAM image and the flash payload come
# from the RTL Makefile, which writes them under rtl/build.
generated:
	$(MAKE) -C $(RTL_DIR) $(GENERATED) $(EMU_OBJS) FLASH="$(FLASH)" CROSS_COMPILE="$(CROSS_COMPILE)"

$(FABRIC_TEST): generated $(KV260_RTL) sim/fabric_test.cpp host/wrhost.c host/wrhost.h Makefile | $(BUILD)
	rm -f $@
	cd $(RTL_DIR) && $(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated --top-module kv260_wikireader \
		-GWIDE_FETCH=$(WIDE_FETCH) -GPIPE_RAM_WRITE=$(PIPE_RAM_WRITE) \
		-GCACHE_INDEX_BITS=$(CACHE_INDEX_BITS) -GSAME_CLOCK=$(SAME_CLOCK) -GCLOCK_HZ=$(CLOCK_HZ) \
		-Ibuild -O3 -Wno-fatal -Wno-lint -Wno-style \
		-CFLAGS "-I$(abspath host) -I$(abspath ../emulator/src) -DKV260_SAME_CLOCK=$(SAME_CLOCK) -DKV260_CLOCK_HZ=$(CLOCK_HZ)" \
		-LDFLAGS "$(addprefix $(abspath $(RTL_DIR))/,$(EMU_OBJS)) $(SDL_LIBS)" \
		-o $(abspath $@) $(SOC_RTL) $(addprefix $(abspath .)/,$(KV260_RTL)) \
		$(abspath sim/fabric_test.cpp) $(abspath host/wrhost.c)

# wremu-kv260 with the Verilated extended core and translation unit as the
# CPU: kv260.c with c33_step and c33_reset renamed to sim/rtl_cpu.cpp.
CC ?= cc
SLIRP_CFLAGS = $(shell pkg-config --cflags slirp)
SLIRP_LIBS = $(shell pkg-config --libs slirp)
RTL_CPU := $(BUILD)/wremu-kv260-rtl
RTL_CPU_OBJ := $(BUILD)/rtl-cpu
RTL_CPU_OBJS := $(addprefix $(RTL_CPU_OBJ)/,$(addsuffix .o,kv260 c33linux c33 frontend mem elf uart \
	itc cmu timer wdt model virtio-virtio virtio-blk virtio-blk-worker virtio-net \
	virtio-input virtio-rng))
RTL_CPU_RTL := c33_core.sv c33_float.sv c33_vector.sv c33_mmu.sv mmu_sim.sv

$(RTL_CPU_OBJ):
	mkdir -p $@

$(RTL_CPU_OBJ)/%.o: ../emulator/src/%.c Makefile | $(RTL_CPU_OBJ)
	$(CC) -O2 -g -Wall -Wno-unused-parameter -MMD -MP -c $< -o $@

$(RTL_CPU_OBJ)/kv260.o: ../emulator/src/kv260.c Makefile | $(RTL_CPU_OBJ)
	$(CC) -O2 -g -Wall -Wno-unused-parameter $(SLIRP_CFLAGS) -MMD -MP \
		-DWREMU_RTL_CPU -Dc33_step=c33_rtl_step -Dc33_reset=c33_rtl_reset -c $< -o $@

$(RTL_CPU_OBJ)/virtio-%.o: virtio/%.c Makefile | $(RTL_CPU_OBJ)
	$(CC) -O2 -g -Wall -Wno-unused-parameter -MMD -MP -c $< -o $@

-include $(RTL_CPU_OBJS:.o=.d)

rtl-cpu: $(RTL_CPU)

$(RTL_CPU): $(addprefix $(RTL_DIR)/,$(RTL_CPU_RTL)) $(RTL_CPU_OBJS) sim/rtl_cpu.cpp Makefile | $(BUILD)
	$(MAKE) -C $(RTL_DIR) build/c33_decode.svh
	rm -f $@
	cd $(RTL_DIR) && $(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated-rtl-cpu --top-module c33_mmu_sim --prefix Vc33KV \
		-Ibuild -O3 \
		-CFLAGS "-I$(abspath ../emulator/src)" \
		-LDFLAGS "$(abspath $(RTL_CPU_OBJS)) $(SLIRP_LIBS) -pthread" \
		-o $(abspath $@) $(RTL_CPU_RTL) $(abspath sim/rtl_cpu.cpp)

# The C33 Linux machine's fabric with the ARM side played by
# sim/linux_test.cpp, which takes wremu-kv260's command line.
LINUX_TEST := $(BUILD)/linux-test
LINUX_TRAIN := $(BUILD)/linux-test-train
LINUX_PGO := $(BUILD)/linux-test-pgo
LINUX_PROFILE := $(BUILD)/linux.profdata
LINUX_RTL := c33_core.sv c33_float.sv c33_vector.sv c33_mmu.sv wikireader_timer16.sv \
	wikireader_itc.sv wikireader_reg_ram.sv boards/tang_primer_20k/ddr3_cache.sv
LINUX_KV260_RTL := rtl/kv260_l2.sv rtl/kv260_linux_console.sv rtl/kv260_linux_io.sv rtl/kv260_smp.sv rtl/kv260_c33_linux.sv
LINUX_C_OBJS := $(addprefix $(RTL_CPU_OBJ)/virtio-,$(addsuffix .o,virtio blk net input rng)) \
	$(RTL_CPU_OBJ)/c33linux.o

$(RTL_CPU_OBJ)/c33linux.o: host/c33linux.c host/c33linux.h Makefile | $(RTL_CPU_OBJ)
	$(CC) -O2 -g -Wall -Wextra -c $< -o $@

linux-test: $(LINUX_TEST)
.PHONY: linux-test-pgo
linux-test-pgo: $(LINUX_PGO)

test-window: $(LINUX_TEST) $(BUILD)/window-copy-test
	$(BUILD)/window-copy-test
	$(LINUX_TEST) --test-window
	$(LINUX_TEST) --test-map
	$(LINUX_TEST) --test-map -H

# Exercise the asymmetric instruction RAM at the Linux cache size.
.PHONY: test-l1 test-l1-verilator test-l2
test-l1:
	$(MAKE) -C $(RTL_DIR) PRIMER_CACHE_INDEX_BITS=$(LINUX_CACHE_INDEX_BITS) primer-split-cache-test

# Replay the same byte-model checks with additional traffic patterns.
L1_SEEDS ?= 1 42 31415
L1_SIM := $(BUILD)/l1-split-$(LINUX_CACHE_INDEX_BITS)
test-l1-verilator: $(L1_SIM)
	$< +split_tags
	@set -e; for seed in $(L1_SEEDS); do \
		echo "Split L1 seed $$seed"; $< +verilator+seed+$$seed; \
	done

$(L1_SIM): $(addprefix $(RTL_DIR)/boards/tang_primer_20k/,ddr3_cache.sv ddr3_test.sv) Makefile | $(BUILD)
	$(VERILATOR) --binary --timing -j $(VERILATOR_JOBS) -Wno-WIDTH \
		--Mdir $(abspath $@).dir --top-module primer_ddr3_test \
		-GINDEX_BITS=$(LINUX_CACHE_INDEX_BITS) -GSAME_CLOCK=1 -GDATA_PREFETCH=1 \
		-GSTREAM_BUFFER=1 -GEXTRA_READ_PORT=1 -GASSOCIATIVE_FETCH=$(if $(filter 13,$(LINUX_CACHE_INDEX_BITS)),1,0) \
		-o $(abspath $@) $(filter %.sv,$^)

test-l2: $(BUILD)/l2-writes $(BUILD)/l2-mapped-writes $(BUILD)/l2-forward $(BUILD)/l2-stream $(BUILD)/l2-chain
	$(VVP) $(BUILD)/l2-writes
	$(VVP) $(BUILD)/l2-mapped-writes
	$(VVP) $(BUILD)/l2-forward
	$(BUILD)/l2-stream
	$(BUILD)/l2-chain 0
	$(BUILD)/l2-chain 1
	$(BUILD)/l2-chain 1 7

$(BUILD)/l2-writes: rtl/kv260_l2.sv sim/l2_writes.sv | $(BUILD)
	$(IVERILOG) -g2012 -s l2_writes -o $@ $^

$(BUILD)/l2-mapped-writes: rtl/kv260_l2.sv sim/l2_writes.sv | $(BUILD)
	$(IVERILOG) -g2012 -s l2_writes -Pl2_writes.MAPPED=1 -o $@ $^

$(BUILD)/l2-forward: rtl/kv260_l2.sv sim/l2_forward.sv | $(BUILD)
	$(IVERILOG) -g2012 -s l2_forward -o $@ $^

$(BUILD)/l2-stream: rtl/kv260_l2.sv sim/l2_stream.cpp Makefile | $(BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated-l2 --top-module kv260_l2 \
		-GLINE_BITS=28 -GSET_BITS=13 "-GREAD_AHEAD=1'b1" "-GSTREAM_BUFFER=1'b1" \
		-o $(abspath $@) $(abspath rtl/kv260_l2.sv sim/l2_stream.cpp)

$(BUILD)/l2-chain: rtl/kv260_l2.sv sim/l2_chain.cpp Makefile | $(BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated-l2-chain --top-module kv260_l2 \
		-GLINE_BITS=28 -GSET_BITS=12 "-GREAD_AHEAD=1'b1" "-GSTREAM_BUFFER=1'b1" \
		"-GPIPE_STORES=1'b1" "-GCHAIN=1'b1" \
		-o $(abspath $@) $(abspath rtl/kv260_l2.sv sim/l2_chain.cpp)

$(BUILD)/internal-ram.elf: sim/internal_ram.s | $(BUILD)
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-none-elf -c -o $(BUILD)/internal-ram.o $<
	$(C33MMU_BIN)/ld.lld -n -Ttext=0x10040000 -o $@ $(BUILD)/internal-ram.o

test-ram: $(LINUX_TEST) $(BUILD)/internal-ram.elf $(LINUX_DTB)
	$(LINUX_TEST) -x -m 256 -k $(BUILD)/internal-ram.elf -d $(LINUX_DTB) -n 1000000

$(BUILD)/smp.elf: sim/smp.s | $(BUILD)
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-none-elf -c -o $(BUILD)/smp.o $<
	$(C33MMU_BIN)/ld.lld -n -Ttext=0x10040000 -o $@ $(BUILD)/smp.o

$(BUILD)/smp-fetch: rtl/kv260_smp.sv sim/smp_fetch.sv | $(BUILD)
	$(IVERILOG) -g2012 -s smp_fetch -o $@ $^

$(BUILD)/smp-data: rtl/kv260_smp.sv sim/smp_data.sv | $(BUILD)
	$(IVERILOG) -g2012 -s smp_data -o $@ $^

$(BUILD)/smp-stress: rtl/kv260_smp.sv sim/smp_stress.sv | $(BUILD)
	$(IVERILOG) -g2012 -s smp_stress -o $@ $^

$(BUILD)/smp-stress-long: rtl/kv260_smp.sv sim/smp_stress.sv Makefile | $(BUILD)
	$(VERILATOR) --binary --timing --assert -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated-smp-stress --top-module smp_stress \
		-GCYCLES=1000000 -o $(abspath $@) $(abspath $(filter %.sv,$^))

.PHONY: test-smp-stress
test-smp-stress: $(BUILD)/smp-stress-long
	@set -e; for seed in 1234af67 86797ecd 81675203 22e4c957; do $< +seed=$$seed; done

.PHONY: test-smp
test-smp: $(LINUX_TEST) $(BUILD)/smp.elf $(BUILD)/smp-fetch $(BUILD)/smp-data $(BUILD)/smp-stress $(LINUX_DTB)
	$(VVP) $(BUILD)/smp-fetch
	$(VVP) $(BUILD)/smp-data
	$(VVP) $(BUILD)/smp-stress
	$(LINUX_TEST) -x -m 256 -k $(BUILD)/smp.elf -d $(LINUX_DTB) -n 300000

$(BUILD)/window-copy-test: sim/window_copy_test.c arm/c33-window.h | $(BUILD)
	$(CC) $(CFLAGS) -std=c11 -O2 -Wall -Wextra -o $@ $<

test-console: $(BUILD)/linux-console-test
	$<

$(BUILD)/linux-console-test: rtl/kv260_linux_console.sv sim/linux_console_test.cpp Makefile | $(BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) --Mdir $(abspath $(BUILD))/verilated-console \
		--top-module kv260_linux_console -o $(abspath $@) $< $(abspath sim/linux_console_test.cpp)

.PHONY: test-control
test-control: $(BUILD)/control-test
	$(BUILD)/control-test

$(BUILD)/control-test: sim/control_test.c host/test-control.h host/c33linux.h virtio/virtio.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -Wall -Wextra -Ihost -o $@ $<

.PHONY: test-net
test-net: $(BUILD)/net-test
	$(BUILD)/net-test

$(BUILD)/net-test: sim/net_test.c virtio/virtio.c virtio/net.c virtio/virtio.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -Wall -Wextra -Ivirtio -o $@ $(filter %.c,$^)

.PHONY: test-blk
test-blk: $(BUILD)/blk-test
	$(BUILD)/blk-test

$(BUILD)/blk-test: sim/blk_test.c virtio/blk-worker.c virtio/blk-worker.h virtio/virtio.c virtio/blk.c virtio/virtio.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -Wall -Wextra -pthread -Ivirtio -o $@ $(filter %.c,$^)

test-rng: $(BUILD)/rng-test
	$(BUILD)/rng-test

$(BUILD)/rng-test: sim/rng_test.c virtio/virtio.c virtio/rng.c virtio/virtio.h | $(BUILD)
	$(CC) $(CFLAGS) -O2 -Wall -Wextra -Ivirtio -o $@ $(filter %.c,$^)

# A make variable change alone doesn't invalidate the Verilated machine.
$(BUILD)/linux-config: FORCE | $(BUILD)
	@config="$(LINUX_CLOCK_HZ) $(LINUX_CACHE_INDEX_BITS) $(LINUX_CORES) $(SMP_I_BITS) $(SMP_D_BITS) $(L2_SET_BITS)"; \
		test -f $@ && test "$$(cat $@)" = "$$config" || echo "$$config" > $@

# Train on the AXI window and early Linux boot without a guest disk.
# Hitting the simulator's clock limit normally exits with status 1.
$(LINUX_PROFILE): $(LINUX_TRAIN) $(LINUX_KERNEL) $(LINUX_DTB)
	LLVM_PROFILE_FILE=$(BUILD)/window.profraw $(LINUX_TRAIN) --test-window
	@status=0; LLVM_PROFILE_FILE=$(BUILD)/boot.profraw $(LINUX_TRAIN) -x -m 256 \
		-k $(LINUX_KERNEL) -d $(LINUX_DTB) -n 9500000 </dev/null >$(BUILD)/train.log 2>&1 || status=$$?; \
		test $$status = 1 && grep -F 'stopped (clock limit) after 9500000 clocks, 0 AXI errors' $(BUILD)/train.log \
		|| { cat $(BUILD)/train.log >&2; exit 1; }
	$(LLVM_PROFDATA) merge $(BUILD)/window.profraw $(BUILD)/boot.profraw -o $@

$(LINUX_TRAIN): PROFILE_FLAGS := -fprofile-instr-generate
$(LINUX_PGO): PROFILE_FLAGS := -fprofile-instr-use=$(abspath $(LINUX_PROFILE))
$(LINUX_PGO): $(LINUX_PROFILE)
# A new profile changes the compiled objects even when the RTL is identical.
$(LINUX_TRAIN) $(LINUX_PGO): PROFILE_MAKE := -B CXX=$(PGO_CXX) LINK=$(PGO_CXX)

$(LINUX_TEST) $(LINUX_TRAIN) $(LINUX_PGO): $(addprefix $(RTL_DIR)/,$(LINUX_RTL)) $(LINUX_KV260_RTL) $(LINUX_C_OBJS) \
		sim/linux_test.cpp host/c33linux.h host/goldfish-rtc.h host/test-control.h \
		$(BUILD)/linux-config Makefile | $(BUILD)
	$(MAKE) -C $(RTL_DIR) build/c33_decode.svh
	rm -f $@
	cd $(RTL_DIR) && $(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/$(patsubst linux-test%,verilated-linux%,$(@F)) --top-module kv260_c33_linux \
		-GCACHE_INDEX_BITS=$(LINUX_CACHE_INDEX_BITS) -GCLOCK_HZ=$(LINUX_CLOCK_HZ) \
		-GCORES=$(LINUX_CORES) -GSMP_I_BITS=$(SMP_I_BITS) -GSMP_D_BITS=$(SMP_D_BITS) \
		-GL2_SET_BITS=$(L2_SET_BITS) \
		-Ibuild -O3 -MAKEFLAGS "OPT_FAST=-O3 $(PROFILE_MAKE)" -Wno-fatal -Wno-lint -Wno-style \
		-CFLAGS "$(PROFILE_FLAGS) -DLINUX_CORES=$(LINUX_CORES) -I$(abspath virtio) -I$(abspath host)" \
		-LDFLAGS "$(PROFILE_FLAGS) $(abspath $(LINUX_C_OBJS))" \
		-o $(abspath $@) $(LINUX_RTL) $(addprefix $(abspath .)/,$(LINUX_KV260_RTL)) \
		$(abspath sim/linux_test.cpp)

# Runs from rtl/, where the RTL's memory images are found.
fabric-test: $(FABRIC_TEST)
	@test -n "$(CARD)" || { echo "Set CARD to a card image" >&2; exit 2; }
	cd $(RTL_DIR) && $(abspath $(FABRIC_TEST)) $(FABRIC_ARGS) "$(CARD)" $(abspath $(BUILD))/fabric.pgm $(FRAMES)

fpga: generated
	cd $(RTL_DIR) && ../kv260/vm/run.sh vivado -mode batch -nojournal -source ../kv260/fpga/build.tcl \
		-tclargs "$(abspath $(FPGA_OUT))" $(shell awk 'BEGIN {print $(CLOCK_HZ)/1000000}') \
		$(POST_ROUTE_GUARD_NS) $(WIDE_FETCH) $(PIPE_RAM_WRITE)

fpga-linux: | $(BUILD)
	$(MAKE) -C $(RTL_DIR) build/c33_decode.svh
	cd $(BUILD) && $(abspath vm/run.sh) vivado -mode batch -nojournal -source $(abspath fpga/linux.tcl) \
		-tclargs "$(abspath $(FPGA_LINUX_OUT))" $(shell awk 'BEGIN {print $(LINUX_CLOCK_HZ)/1000000}') \
		$(POST_ROUTE_GUARD_NS) $(LINUX_CACHE_INDEX_BITS) $(LINUX_CORES) $(SMP_I_BITS) $(SMP_D_BITS) \
		$(L2_SET_BITS) $(SMP_I_ULTRA) $(SMP_D_ULTRA)

clean:
	rm -rf $(BUILD)
