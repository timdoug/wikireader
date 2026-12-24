# The ARM side of the KV260 fabrics, built on the board (Ubuntu for Kria):
# wikireaderd for the WikiReader and c33-linuxd for the C33 Linux machine.
#
#   sudo apt install build-essential libsdl2-dev libdrm-dev device-tree-compiler \
#       linux-headers-$(uname -r)
#   make && sudo make install
#
# install puts the bitstream, overlay and shell.json in xmutil's directory for
# the kv260-wikireader app, the driver under /lib/modules, and wikireaderd and
# c33-linuxd in /usr/local/bin, and wikireader-noshm.so (noshm.c), for a
# window shown over ssh -X, in /usr/local/lib. BITSTREAM is
# kv260-wikireader.bit.bin from the Vivado build (kv260/fpga/build.tcl).
# install-c33-linux does the same for the kv260-c33-linux app with
# C33_BITSTREAM, kv260-c33-linux.bit.bin from kv260/fpga/linux.tcl.

CFLAGS ?= -O2 -Wall -Wextra
SDL_CFLAGS = $(shell pkg-config --cflags sdl2)
SDL_LIBS = $(shell pkg-config --libs sdl2)
DRM_CFLAGS = $(shell pkg-config --cflags libdrm)
DRM_LIBS = $(shell pkg-config --libs libdrm)
KDIR ?= /lib/modules/$(shell uname -r)/build
BITSTREAM ?= kv260-wikireader.bit.bin
C33_BITSTREAM ?= kv260-c33-linux.bit.bin
FIRMWARE := /lib/firmware/xilinx/kv260-wikireader
C33_FIRMWARE := /lib/firmware/xilinx/kv260-c33-linux
VIRTIO := ../virtio/virtio.c ../virtio/blk.c ../virtio/blk-worker.c ../virtio/net.c ../virtio/input.c ../virtio/rng.c

.PHONY: all module install install-c33-linux install-machine clean
all: wikireaderd wikireader-noshm.so c33-linuxd kv260-wikireader.dtbo kv260-c33-linux.dtbo module

wikireaderd: wikireaderd.c wr-board.c wr-board.h ../host/wrhost.c ../host/wrhost.h
	$(CC) $(CFLAGS) -I../host $(SDL_CFLAGS) $(DRM_CFLAGS) -o $@ wikireaderd.c wr-board.c \
		../host/wrhost.c $(SDL_LIBS) $(DRM_LIBS) -lpthread

wikireader-noshm.so: noshm.c
	$(CC) $(CFLAGS) -shared -fPIC -o $@ noshm.c

c33-linuxd: c33-linuxd.c c33-board.c c33-board.h c33-motion.h c33-window.h driver/wikireader-kv260.h \
		../host/c33tap.c ../host/c33tap.h \
		../host/c33linux.c ../host/c33linux.h $(VIRTIO) ../virtio/virtio.h ../virtio/blk-worker.h
	$(CC) $(CFLAGS) -Wno-unused-parameter -I../virtio -I../host -Idriver $(SDL_CFLAGS) \
		$(DRM_CFLAGS) -pthread -o $@ c33-linuxd.c c33-board.c ../host/c33linux.c ../host/c33tap.c $(VIRTIO) \
		$(SDL_LIBS) $(DRM_LIBS)

window-bench: window-bench.c c33-window.h driver/wikireader-kv260.h ../host/c33linux.h
	$(CC) $(CFLAGS) -o $@ $<

.PHONY: test-motion
test-motion: motion-test
	./motion-test

motion-test: motion-test.c c33-motion.h ../virtio/virtio.h
	$(CC) $(CFLAGS) -I../virtio -o $@ $<

%.dtbo: %.dtso
	dtc -@ -I dts -O dtb -o $@ $<

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver modules

install: all
	install -d $(FIRMWARE)
	install -m 644 $(BITSTREAM) $(FIRMWARE)/kv260-wikireader.bit.bin
	install -m 644 kv260-wikireader.dtbo shell.json $(FIRMWARE)/
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver modules_install
	depmod -a
	install -m 755 wikireaderd c33-linuxd /usr/local/bin/
	install -m 644 wikireader-noshm.so /usr/local/lib/

install-c33-linux: all
	install -d $(C33_FIRMWARE)
	install -m 644 $(C33_BITSTREAM) $(C33_FIRMWARE)/kv260-c33-linux.bit.bin
	install -m 644 kv260-c33-linux.dtbo $(C33_FIRMWARE)/
	install -m 644 shell.json $(C33_FIRMWARE)/
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver modules_install
	depmod -a
	install -m 755 c33-linuxd /usr/local/bin/

# Start a machine at power-on; "sudo kv260-machine c33" enables it.
install-machine:
	install -m 755 kv260-machine /usr/local/sbin/
	install -m 644 kv260-machine.service /etc/systemd/system/
	[ -e /etc/default/kv260-machine ] || \
		install -m 644 kv260-machine.default /etc/default/kv260-machine
	systemctl daemon-reload

clean:
	rm -f wikireaderd wikireader-noshm.so c33-linuxd window-bench motion-test kv260-wikireader.dtbo kv260-c33-linux.dtbo
	$(MAKE) -C $(KDIR) M=$(CURDIR)/driver clean
