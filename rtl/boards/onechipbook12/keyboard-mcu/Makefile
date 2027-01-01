# "make" builds the firmware with sdcc. "make check" runs the tests in emu.
B ?= build
SDCC ?= sdcc

$(B)/keyboard.bin: keyboard.c | $(B)
	$(SDCC) -mmcs51 --model-large --iram-size 256 --xram-size 2048 --code-size 32768 \
		--opt-code-speed -o $(B)/ $<
	makebin -p $(B)/keyboard.ihx $@
$(B)/emu: emu.c | $(B)
	$(CC) -O2 -w -o $@ $<
$(B):
	mkdir -p $@
check: $(B)/emu $(B)/keyboard.bin
	python3 -I test.py $(B)/emu $(B)/keyboard.bin
clean:
	rm -rf build
.PHONY: check clean
