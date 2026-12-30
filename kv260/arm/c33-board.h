/*
 * The board display and input of c33-linuxd -o (c33-board.c): the PS
 * display controller scans the guest framebuffer out of guest RAM, and the
 * USB keyboards and mice on the board are the virtio keyboard and mouse.
 */
#ifndef C33_BOARD_H
#define C33_BOARD_H

#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "virtio.h"
#include "c33linux.h"

/*
 * Exports the reserved guest RAM at offset from the machine device as a
 * dma-buf, and shows it in 32-bit color on the first connected output
 * of the DRM device at path. On failure, err holds the reason.
 */
bool board_display_open(const char *path, int machine, uint32_t offset, const struct c33_video *video,
			char *err, size_t errlen);

/* Puts back the output configuration found by board_display_open(). */
void board_display_close(void);

/* The open input devices, at most BOARD_INPUTS. */
#define BOARD_INPUTS	16

/*
 * Opens and grabs the keyboards and mice under /dev/input that are not
 * open yet, at most once a second. Returns the number of open devices.
 */
unsigned board_input_scan(void);

/* Fills p with a pollfd for each open device and returns the count. */
unsigned board_input_pollfds(struct pollfd *p);

/* Wake poll for pending motion even when the mouse stops. Times in ms. */
int board_input_timeout(uint64_t now, int timeout);

/*
 * Passes the events waiting on the devices whose pollfds in p report input
 * to the keyboard and mouse, and closes devices that have gone. The machine
 * must be held: the events go into guest RAM.
 */
void board_input_service(const struct pollfd *p, unsigned n, uint64_t now,
			 struct virtio_input *keyboard, struct virtio_input *mouse);

#endif
