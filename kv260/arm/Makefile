# The KV260 WikiReader's ARM side, built on the board (Ubuntu for Kria):
#
#   sudo apt install build-essential libsdl2-dev device-tree-compiler \
#       linux-headers-$(uname -r)
#   make && sudo make install
#
# install puts the bitstream, overlay and shell.json in xmutil's directory for
# the kv260-wikireader app, the driver under /lib/modules, and wikireaderd in
# /usr/local/bin. BITSTREAM is kv260-wikireader.bit.bin from the Vivado
# build (kv260/fpga/build.tcl).

CFLAGS ?= -O2 -Wall -Wextra
SDL_CFLAGS = $(shell pkg-config --cflags sdl2)
SDL_LIBS = $(shell pkg-config --libs sdl2)
KDIR ?= /lib/modules/$(shell uname -r)/build
BITSTREAM ?= kv260-wikireader.bit.bin
FIRMWARE := /lib/firmware/xilinx/kv260-wikireader

.PHONY: all module install clean
all: wikireaderd kv260-wikireader.dtbo module

wikireaderd: wikireaderd.c ../host/wrhost.c ../host/wrhost.h
	$(CC) $(CFLAGS) -I../host $(SDL_CFLAGS) -o $@ wikireaderd.c ../host/wrhost.c $(SDL_LIBS) -lpthread

kv260-wikireader.dtbo: kv260-wikireader.dtso
	dtc -@ -I dts -O dtb -o $@ $<

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver modules

install: all
	install -d $(FIRMWARE)
	install -m 644 $(BITSTREAM) $(FIRMWARE)/kv260-wikireader.bit.bin
	install -m 644 kv260-wikireader.dtbo shell.json $(FIRMWARE)/
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver modules_install
	depmod -a
	install -m 755 wikireaderd /usr/local/bin/

clean:
	rm -f wikireaderd kv260-wikireader.dtbo
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver clean
