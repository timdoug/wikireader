/*
 * The board display and input of wikireaderd -o (wr-board.c): the panel on
 * the HDMI and DisplayPort connectors, and a USB mouse as the finger.
 */
#ifndef WR_BOARD_H
#define WR_BOARD_H

#include <stdatomic.h>
#include <stdbool.h>

#include "wrhost.h"

/*
 * Shows the panel and three buttons on the first connected output of the
 * DRM device at path and passes the USB mice and keyboards to the
 * WikiReader until quit is set. Returns false if the display cannot be set.
 */
bool wr_board_run(struct wrhost *w, const char *path, atomic_bool *quit);

#endif
