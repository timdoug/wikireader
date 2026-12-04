#ifndef UART_H
#define UART_H

#include <stdio.h>
#include "mem.h"
#include "itc.h"
#include "cmu.h"

struct uart {
	FILE         *out;
	int           peer;                   /* a host socket that also gets
	                                         each byte sent, or -1 */
	struct itc   *itc;
	uint8_t       rx[4], rx_head, rx_count, control, errors;
	uint8_t       irda, brtrdl, brtrdm;   /* the baud rate, as programmed */
	const uint64_t *clock;                /* the CPU's cycle count, if timed */
	const struct cmu *cmu;                /* EFSIO clock gates, if modelled */
	unsigned long gated_accesses;         /* register traffic while unclocked */
	uint64_t      tx_done;                /* when the shift register frees */
	bool          tx_buffered;            /* a byte waiting behind it */
	bool          tx_immediate;           /* complete console output on write */
	unsigned long tx_count;
	char          capture[4096];
	size_t        capture_len;
	char          trace_line[256];
	size_t        trace_line_len;
	const char   *wait_lines;             /* '|'-separated lines to see */
	uint32_t      wait_seen;              /* one bit for each seen */
	bool          wait_done;              /* every one of them printed */
};

void uart_attach(struct mem *m, struct uart *u, FILE *out);
/* Time transmission by this clock; without one a write completes at once. */
void uart_set_clock(struct uart *u, const uint64_t *clock);
/* Where to read the EFSIO clock gates; without one the port is always on. */
void uart_set_cmu(struct uart *u, const struct cmu *cmu);

void uart_reset(struct uart *u);
bool uart_can_receive(const struct uart *u);
bool uart_receive(struct uart *u, uint8_t byte);
void uart_poll(struct uart *u);
/* Watch the console for every one of LINES ('|'-separated, at most 32,
   each matching the end of a printed line), in any order; wait_done is set
   once all have been printed. */
void uart_wait_for_lines(struct uart *u, const char *lines);
/* When a byte waiting to transmit empties the buffer, if one is waiting. */
bool uart_deadline(const struct uart *u, uint64_t *at);

#endif /* UART_H */
