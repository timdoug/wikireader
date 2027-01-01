# "make" builds the firmware with sdcc. "make check" runs the tests with the
# FPGA side of the link in Verilator.
B ?= build
SDCC ?= sdcc
VERILATOR ?= verilator
RTL = ../keyboard.sv ../../../wikireader_ctp.sv

$(B)/keyboard.bin: keyboard.c | $(B)
	$(SDCC) -mmcs51 --model-large --iram-size 256 --xram-size 2048 --code-size 32768 \
		--opt-code-speed -o $(B)/ $<
	makebin -p $(B)/keyboard.ihx $@
$(B)/stc8.o: stc8.c stc8.h | $(B)
	$(CC) -O2 -w -c -o $@ $<
$(B)/bench: bench.cpp stc8.h $(B)/stc8.o $(RTL)
	$(VERILATOR) --cc --exe --build -O3 --Mdir $(B)/verilated --top-module onechipbook12_keyboard \
		-CFLAGS "-O2 -I$(CURDIR)" -o $(abspath $@) $(RTL) $(abspath bench.cpp) $(abspath $(B)/stc8.o)
$(B):
	mkdir -p $@
check: $(B)/bench $(B)/keyboard.bin
	python3 -I test.py $(B)/bench $(B)/keyboard.bin
clean:
	rm -rf build
.PHONY: check clean
