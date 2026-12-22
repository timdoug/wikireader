/*
 * Virtio input device (virtio 1.2, 5.8): a keyboard, a relative mouse or
 * an absolute pointer.
 */
#include <string.h>

#include "virtio.h"

#define EVENTQ		0
#define STATUSQ		1

#define CFG_ID_NAME	0x01
#define CFG_ID_DEVIDS	0x03
#define CFG_EV_BITS	0x11
#define CFG_ABS_INFO	0x12

/* <linux/input-event-codes.h> */
#define EV_SYN		0x00
#define EV_KEY		0x01
#define EV_REL		0x02
#define EV_ABS		0x03
#define EV_REP		0x14
#define KEY_MAX_PC	0xff	/* the last code a PC keyboard sends */
#define BTN_LEFT	0x110
#define BTN_RIGHT	0x111
#define BTN_MIDDLE	0x112
#define REL_X		0x00
#define REL_Y		0x01
#define REL_WHEEL	0x08
#define ABS_X		0x00
#define ABS_Y		0x01
#define BUS_VIRTUAL	0x06

static void set_bit(uint8_t *bits, unsigned n)
{
	bits[n / 8] |= 1u << (n % 8);
}

/* The size and data for the current select and subsel (5.8.4). */
static unsigned config_data(const struct virtio_input *in, uint8_t data[128])
{
	bool kbd = in->kind == VIRTIO_INPUT_KEYBOARD;
	bool tablet = in->kind == VIRTIO_INPUT_TABLET;

	memset(data, 0, 128);
	switch (in->select) {
	case CFG_ID_NAME: {
		const char *name = kbd ? "C33 virtio keyboard" :
				   tablet ? "C33 virtio tablet" : "C33 virtio mouse";

		memcpy(data, name, strlen(name));
		return (unsigned)strlen(name);
	}
	case CFG_ID_DEVIDS: {
		uint16_t ids[4] = { BUS_VIRTUAL, 0x0c33, (uint16_t)(in->kind + 1), 1 };

		memcpy(data, ids, sizeof ids);
		return sizeof ids;
	}
	case CFG_EV_BITS:
		if (in->subsel == EV_KEY) {
			if (kbd) {
				for (unsigned k = 1; k <= KEY_MAX_PC; k++)
					set_bit(data, k);
				return (KEY_MAX_PC + 8) / 8;
			}
			set_bit(data, BTN_LEFT);
			set_bit(data, BTN_RIGHT);
			set_bit(data, BTN_MIDDLE);
			return BTN_MIDDLE / 8 + 1;
		}
		if (in->subsel == EV_REP && kbd)
			return 1;
		if (in->subsel == EV_REL && !kbd) {
			if (!tablet) {
				set_bit(data, REL_X);
				set_bit(data, REL_Y);
			}
			set_bit(data, REL_WHEEL);
			return 2;
		}
		if (in->subsel == EV_ABS && tablet) {
			set_bit(data, ABS_X);
			set_bit(data, ABS_Y);
			return 1;
		}
		return 0;
	case CFG_ABS_INFO:
		/* struct virtio_input_absinfo: min, max, fuzz, flat, res. */
		if (tablet && (in->subsel == ABS_X || in->subsel == ABS_Y)) {
			uint32_t info[5] = { 0, VIRTIO_INPUT_ABS_MAX, 0, 0, 0 };

			memcpy(data, info, sizeof info);
			return sizeof info;
		}
		return 0;
	}
	return 0;
}

static uint32_t input_config_read(struct virtio_dev *d, uint32_t off,
				  unsigned size)
{
	struct virtio_input *in = (struct virtio_input *)d;
	uint8_t cfg[136] = { 0 };
	uint32_t v = 0;

	cfg[0] = in->select;
	cfg[1] = in->subsel;
	cfg[2] = (uint8_t)config_data(in, cfg + 8);
	if (off < sizeof cfg && size <= sizeof cfg - off)
		memcpy(&v, cfg + off, size);
	return v;
}

static void input_config_write(struct virtio_dev *d, uint32_t off,
			       unsigned size, uint32_t val)
{
	struct virtio_input *in = (struct virtio_input *)d;

	/* Byte writes to select and subsel, or one halfword covering both. */
	if (off == 0) {
		in->select = (uint8_t)val;
		if (size >= 2)
			in->subsel = (uint8_t)(val >> 8);
	} else if (off == 1) {
		in->subsel = (uint8_t)val;
	}
}

static void flush(struct virtio_input *in)
{
	unsigned sent = 0;
	struct virtio_chain c;

	while (sent < in->npending && virtio_pop(&in->dev, EVENTQ, &c)) {
		uint8_t ev[8];

		memcpy(ev, &in->pending[sent].type, 2);
		memcpy(ev + 2, &in->pending[sent].code, 2);
		memcpy(ev + 4, &in->pending[sent].value, 4);
		virtio_push(&in->dev, EVENTQ, &c,
			    (uint32_t)virtio_chain_write(&c, 0, ev, sizeof ev));
		sent++;
	}
	memmove(in->pending, in->pending + sent,
		(in->npending - sent) * sizeof in->pending[0]);
	in->npending -= sent;
}

static void input_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_input *in = (struct virtio_input *)d;
	struct virtio_chain c;

	if (q == EVENTQ) {
		flush(in);
		return;
	}
	/* LED state from the guest: taken and returned unread. */
	while (virtio_pop(d, STATUSQ, &c))
		virtio_push(d, STATUSQ, &c, 0);
}

static void input_reset(struct virtio_dev *d)
{
	struct virtio_input *in = (struct virtio_input *)d;

	in->select = in->subsel = 0;
	in->npending = 0;
}

static const struct virtio_ops input_ops = {
	.notify = input_notify,
	.config_read = input_config_read,
	.config_write = input_config_write,
	.reset = input_reset,
};

void virtio_input_init(struct virtio_input *in, enum virtio_input_kind kind)
{
	virtio_init(&in->dev, VIRTIO_ID_INPUT, 0, 2, &input_ops);
	in->kind = kind;
	in->select = in->subsel = 0;
	in->npending = 0;
}

void virtio_input_event(struct virtio_input *in, uint16_t type, uint16_t code,
			uint32_t value)
{
	if (!virtio_queue_ready(&in->dev, EVENTQ))
		return;
	/* A full queue drops the oldest report, a whole one up to its EV_SYN. */
	if (in->npending == sizeof in->pending / sizeof in->pending[0]) {
		unsigned k = 0;

		while (k < in->npending && in->pending[k].type != EV_SYN)
			k++;
		k = k < in->npending ? k + 1 : in->npending;
		memmove(in->pending, in->pending + k,
			(in->npending - k) * sizeof in->pending[0]);
		in->npending -= k;
	}
	in->pending[in->npending].type = type;
	in->pending[in->npending].code = code;
	in->pending[in->npending].value = value;
	in->npending++;
	flush(in);
}
