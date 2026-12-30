# The KV260 C33ext machine: fabric simulation, tests and FPGA build.
#
#   make -C kv260 linux-test                    the machine in Verilator
#   make -C kv260 test-smp                      the cluster
#   make -C kv260 test-smp-stress               longer cache and DMA tests
#   make -C kv260 fpga-linux                    Vivado build in the VM

PYTHON ?= python3
VERILATOR ?= verilator
IVERILOG ?= iverilog
VVP ?= vvp
VERILATOR_JOBS ?= 4
# C33ext programs.
C33MMU_BIN ?= $(abspath ../host-tools/toolchain-c33/work/llvm-build/bin)
CLOCK_HZ ?= 160000000
FPGA_OUT ?= /tmp/kv260-vivado/c33-linux
# Setup uncertainty during the optimization after routing, in ns.
POST_ROUTE_GUARD_NS ?= 0.20
LINUX_DTB ?= ../linux/artifacts/kv260-mmu/quad-160-vector/kv260.dtb
LINUX_KERNEL ?= ../linux/artifacts/kv260-mmu/quad-160-vector/vmlinux
LLVM_PROFDATA ?= $(if $(filter Darwin,$(shell uname -s)),xcrun llvm-profdata,llvm-profdata)
PGO_CXX ?= clang++

RTL_DIR := ../rtl
BUILD := build
.PHONY: all linux-test test-window test-ram test-rng test-console fpga-linux clean FORCE
all: linux-test

$(BUILD):
	mkdir -p $@

CC ?= cc
HOST_OBJ := $(BUILD)/host

$(HOST_OBJ):
	mkdir -p $@

$(HOST_OBJ)/virtio-%.o: virtio/%.c Makefile | $(HOST_OBJ)
	$(CC) -O2 -g -Wall -Wno-unused-parameter -MMD -MP -c $< -o $@

# The fabric with the ARM side played by sim/linux_test.cpp, which takes
# the command line of wremu-kv260.
LINUX_TEST := $(BUILD)/linux-test
LINUX_TRAIN := $(BUILD)/linux-test-train
LINUX_PGO := $(BUILD)/linux-test-pgo
LINUX_PROFILE := $(BUILD)/linux.profdata
LINUX_RTL := c33_core.sv c33_float.sv c33_vector.sv c33_mmu.sv wikireader_timer16.sv \
	wikireader_itc.sv wikireader_reg_ram.sv
LINUX_KV260_RTL := rtl/kv260_l2.sv rtl/kv260_linux_console.sv rtl/kv260_linux_io.sv rtl/kv260_smp.sv rtl/kv260_c33_linux.sv
LINUX_C_OBJS := $(addprefix $(HOST_OBJ)/virtio-,$(addsuffix .o,virtio blk net input rng)) \
	$(HOST_OBJ)/c33linux.o

-include $(LINUX_C_OBJS:.o=.d)

$(HOST_OBJ)/c33linux.o: host/c33linux.c host/c33linux.h Makefile | $(HOST_OBJ)
	$(CC) -O2 -g -Wall -Wextra -c $< -o $@

linux-test: $(LINUX_TEST)
.PHONY: linux-test-pgo
linux-test-pgo: $(LINUX_PGO)

test-window: $(LINUX_TEST) $(BUILD)/window-copy-test
	$(BUILD)/window-copy-test
	$(LINUX_TEST) --test-window
	$(LINUX_TEST) --test-map
	$(LINUX_TEST) --test-map -H

.PHONY: test-l2
test-l2: $(BUILD)/l2-writes $(BUILD)/l2-mapped-writes $(BUILD)/l2-chain
	$(VVP) $(BUILD)/l2-writes
	$(VVP) $(BUILD)/l2-mapped-writes
	$(BUILD)/l2-chain 0
	$(BUILD)/l2-chain 1
	$(BUILD)/l2-chain 1 7

$(BUILD)/l2-writes: rtl/kv260_l2.sv sim/l2_writes.sv | $(BUILD)
	$(IVERILOG) -g2012 -s l2_writes -o $@ $^

$(BUILD)/l2-mapped-writes: rtl/kv260_l2.sv sim/l2_writes.sv | $(BUILD)
	$(IVERILOG) -g2012 -s l2_writes -Pl2_writes.MAPPED=1 -o $@ $^

$(BUILD)/l2-chain: rtl/kv260_l2.sv sim/l2_chain.cpp Makefile | $(BUILD)
	$(VERILATOR) --cc --exe --build -j $(VERILATOR_JOBS) \
		--Mdir $(abspath $(BUILD))/verilated-l2-chain --top-module kv260_l2 \
		-o $(abspath $@) $(abspath rtl/kv260_l2.sv sim/l2_chain.cpp)

$(BUILD)/internal-ram.elf: sim/internal_ram.s | $(BUILD)
	$(C33MMU_BIN)/clang --target=c33mmu-unknown-none-elf -c -o $(BUILD)/internal-ram.o $<
	$(C33MMU_BIN)/ld.lld -n -Ttext=0x10040000 -o $@ $(BUILD)/internal-ram.o

test-ram: $(LINUX_TEST) $(BUILD)/internal-ram.elf $(LINUX_DTB)
	$(LINUX_TEST) -m 256 -k $(BUILD)/internal-ram.elf -d $(LINUX_DTB) -n 1000000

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
	$(LINUX_TEST) -m 256 -k $(BUILD)/smp.elf -d $(LINUX_DTB) -n 300000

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
	@config="$(CLOCK_HZ)"; \
		test -f $@ && test "$$(cat $@)" = "$$config" || echo "$$config" > $@

# Train on the AXI window and early Linux boot without a guest disk.
# Hitting the simulator's clock limit normally exits with status 1.
$(LINUX_PROFILE): $(LINUX_TRAIN) $(LINUX_KERNEL) $(LINUX_DTB)
	LLVM_PROFILE_FILE=$(BUILD)/window.profraw $(LINUX_TRAIN) --test-window
	@status=0; LLVM_PROFILE_FILE=$(BUILD)/boot.profraw $(LINUX_TRAIN) -m 256 \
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
		-GCLOCK_HZ=$(CLOCK_HZ) \
		-Ibuild -O3 -MAKEFLAGS "OPT_FAST=-O3 $(PROFILE_MAKE)" -Wno-fatal -Wno-lint -Wno-style \
		-CFLAGS "$(PROFILE_FLAGS) -I$(abspath virtio) -I$(abspath host)" \
		-LDFLAGS "$(PROFILE_FLAGS) $(abspath $(LINUX_C_OBJS))" \
		-o $(abspath $@) $(LINUX_RTL) $(addprefix $(abspath .)/,$(LINUX_KV260_RTL)) \
		$(abspath sim/linux_test.cpp)

fpga-linux: | $(BUILD)
	$(MAKE) -C $(RTL_DIR) build/c33_decode.svh
	cd $(BUILD) && $(abspath vm/run.sh) vivado -mode batch -nojournal -source $(abspath fpga/linux.tcl) \
		-tclargs "$(abspath $(FPGA_OUT))" $(shell awk 'BEGIN {print $(CLOCK_HZ)/1000000}') \
		$(POST_ROUTE_GUARD_NS)

clean:
	rm -rf $(BUILD)
