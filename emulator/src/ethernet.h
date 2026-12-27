/*
 * The Ethernet MAC of the FPGA builds (rtl/wikireader_ethernet.sv): the
 * register layout of the OpenCores 10/100 MAC that the ethoc driver of Linux
 * reads, with the packet buffers beside it and an RMII PHY on the MDIO bus.
 * WREMU_ETHERNET=1 attaches it, with a user-mode network (libslirp,
 * 10.0.2.0/24, the host at 10.0.2.2) behind the PHY.
 */
#ifndef WREMU_ETHERNET_H
#define WREMU_ETHERNET_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "itc.h"
#include "lcd.h"
#include "mem.h"

#define ETH_BASE          0x2000u
#define ETH_LEN           0x0800u
#define ETH_BUFFER_BASE   0x4000u
#define ETH_BUFFER_SIZE   1536u
#define ETH_TX_BUFFERS    2u
#define ETH_RX_BUFFERS    5u
#define ETH_BUFFERS       (ETH_TX_BUFFERS + ETH_RX_BUFFERS)
#define ETH_BUFFER_LEN    (ETH_BUFFERS * ETH_BUFFER_SIZE)
/* Descriptor words kept: the next power of two, the count in the RTL. */
#define ETH_DESCRIPTORS   8u
/* Frames from the network that have yet to reach the receive pins. */
#define ETH_QUEUE         256u
#define ETH_FRAME_MAX     1514u

/* The LCD controller word with a bit for each device of an FPGA build. */
#define ETH_FEATURES      0x57460001u

struct eth_frame {
	uint16_t len;
	uint8_t data[ETH_FRAME_MAX];
};

struct ethernet {
	uint32_t moder, int_source, int_mask, tx_bd_num;
	uint32_t mii_address, mii_tx_data, mii_rx_data;
	uint32_t mac[2], hash[2];
	uint32_t bd[ETH_DESCRIPTORS];
	uint8_t buffer[ETH_BUFFER_LEN];
	uint16_t phy[32];
	bool level;

	/* The frame on the transmit pins and the cycle of the last bit. */
	bool tx_busy;
	unsigned tx_index, tx_len;
	uint64_t tx_done;
	uint8_t tx_frame[ETH_BUFFER_SIZE];

	/*
	 * The frames on the way to the receive pins, one after another at
	 * the bit rate. The head frame starts at rx_start and ends at
	 * rx_end; rx_armed is the state of the receive ring at the start.
	 */
	struct eth_frame *queue;
	unsigned head, count;
	uint64_t rx_start, rx_end;
	bool rx_started, rx_armed;
	unsigned rx_index, rx_slot;

	uint64_t mii_done, host_due, idle_debt;
	unsigned long sent, received, filtered, missed, dropped;

	struct itc *itc;
	const uint64_t *cycles;
};

/*
 * The network alone, for another model of the MAC (the RTL in simulation):
 * receive is called with each frame for the guest, and cycles counts guest
 * time at 60 MHz. ethernet_net_poll serves the sockets of the network,
 * waiting up to wait_ms for one.
 */
typedef void (*ethernet_frame_fn)(void *ctx, const uint8_t *frame, size_t len);
bool ethernet_net_start(ethernet_frame_fn receive, void *ctx, const uint64_t *cycles);
void ethernet_net_send(const uint8_t *frame, unsigned len);
void ethernet_net_poll(int wait_ms);

/* True when WREMU_ETHERNET is set and the MAC is attached. cycles is the
 * CPU cycle count. */
bool ethernet_attach(struct mem *m, struct ethernet *e, struct itc *itc,
		     struct lcd *lcd, const uint64_t *cycles);
void ethernet_reset(struct ethernet *e);
/* Finish the frames that are due and serve the host side of the network. */
void ethernet_poll(struct ethernet *e);
/* The cycle of the next event: the latest time for the next poll. */
uint64_t ethernet_deadline(const struct ethernet *e);
/*
 * The CPU is about to skip this many idle cycles. While a socket to a host
 * is open the same time is spent waiting on the host, so that a timeout of
 * the guest does not expire before a reply can arrive.
 */
void ethernet_idle(struct ethernet *e, uint64_t cycles);
void ethernet_report(const struct ethernet *e, FILE *out);

#endif
