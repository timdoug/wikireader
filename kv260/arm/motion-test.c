/* Run on Linux. Record the reports just before they would enter virtio. */
#include <assert.h>
#include <stdio.h>

#include "c33-motion.h"

static struct mouse_motion motion;
static struct mouse_report a, b;
static struct virtio_input mouse;
static struct input_event logbuf[1024];
static unsigned count;

void virtio_input_event(struct virtio_input *device, uint16_t type, uint16_t code, uint32_t value)
{
	assert(device == &mouse && count < sizeof logbuf / sizeof *logbuf);
	logbuf[count++] = (struct input_event){ .type = type, .code = code, .value = (int32_t)value };
}

static void event(struct mouse_report *r, uint64_t now, int type, int code, int value)
{
	struct input_event ev = { .type = type, .code = code, .value = value };

	motion_event(&motion, r, &mouse, &ev, now);
}

static void check(unsigned i, int type, int code, int value)
{
	assert(i < count && logbuf[i].type == type && logbuf[i].code == code);
	assert(logbuf[i].value == value);
}

int main(void)
{
	/* A 1 kHz mouse, then silence. The last partial interval needs a
	 * timer even if the daemon doesn't get another event. */
	for (int i = 0; i < 1000; i++) {
		event(&a, i, EV_REL, REL_X, 2);
		event(&a, i, EV_REL, REL_Y, -1);
		event(&a, i, EV_SYN, SYN_REPORT, 0);
		assert(count == 3 * (1 + (unsigned)i / MOTION_INTERVAL_MS));
	}
	check(0, EV_REL, REL_X, 2);
	check(1, EV_REL, REL_Y, -1);
	check(2, EV_SYN, SYN_REPORT, 0);
	assert(motion_timeout(&motion, 999, 10) == 1);
	assert(motion_timeout(&motion, 999, 0) == 0);
	assert(motion_timeout(&motion, 1000, 10) == 0);
	motion_flush(&motion, &mouse, 1000);
	assert(motion_timeout(&motion, 1000, 10) == 10);
	int x = 0, y = 0;
	for (unsigned i = 0; i < count; i += 3) {
		x += logbuf[i].value;
		y += logbuf[i + 1].value;
		check(i + 2, EV_SYN, SYN_REPORT, 0);
	}
	assert(x == 2000 && y == -1000);

	/* A report split across reads must stay separate from another mouse.
	 * Finish queued motion before the button, even inside the interval. */
	count = 0;
	event(&a, 1001, EV_REL, REL_X, 3);
	event(&a, 1001, EV_SYN, SYN_REPORT, 0);
	event(&a, 1002, EV_REL, REL_Y, -5);
	event(&b, 1003, EV_REL, REL_X, -2);
	event(&b, 1003, EV_KEY, BTN_LEFT, 1);
	event(&b, 1003, EV_REL, REL_Y, 4);
	event(&b, 1003, EV_SYN, SYN_REPORT, 0);
	check(0, EV_REL, REL_X, 3);
	check(1, EV_SYN, SYN_REPORT, 0);
	check(2, EV_REL, REL_X, -2);
	check(3, EV_KEY, BTN_LEFT, 1);
	check(4, EV_REL, REL_Y, 4);
	check(5, EV_SYN, SYN_REPORT, 0);
	event(&a, 1004, EV_SYN, SYN_REPORT, 0);
	event(&b, 1004, EV_REL, REL_WHEEL, 1);
	event(&b, 1004, EV_SYN, SYN_REPORT, 0);
	event(&b, 1004, EV_KEY, BTN_LEFT, 0);
	event(&b, 1004, EV_SYN, SYN_REPORT, 0);
	check(6, EV_REL, REL_Y, -5);
	check(7, EV_SYN, SYN_REPORT, 0);
	check(8, EV_REL, REL_WHEEL, 1);
	check(9, EV_SYN, SYN_REPORT, 0);
	check(10, EV_KEY, BTN_LEFT, 0);
	check(11, EV_SYN, SYN_REPORT, 0);
	assert(count == 12);

	count = 0;
	event(&a, 1005, EV_REL, REL_X, INT32_MAX);
	event(&a, 1005, EV_SYN, SYN_REPORT, 0);
	event(&a, 1006, EV_REL, REL_X, 2);
	event(&a, 1006, EV_SYN, SYN_REPORT, 0);
	motion_flush(&motion, &mouse, 1012);
	check(0, EV_REL, REL_X, INT32_MAX);
	check(1, EV_SYN, SYN_REPORT, 0);
	check(2, EV_REL, REL_X, 2);
	check(3, EV_SYN, SYN_REPORT, 0);
	assert(count == 4);
	puts("C33 mouse motion PASS");
	return 0;
}
