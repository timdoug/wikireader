/* Coalesce relative motion from the board's USB mice before virtio. */
#ifndef C33_MOTION_H
#define C33_MOTION_H

#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>

#include "virtio.h"

/* At most half a 60 Hz frame between reports. The first one after an
 * idle interval goes straight through. */
#define MOTION_INTERVAL_MS 8

/* Keep incomplete evdev reports separate even on a keyboard/mouse pair.
 * Only complete reports enter the single virtio mouse's pending motion. */
struct mouse_report {
	int64_t x, y;
	bool direct;
};

struct mouse_motion {
	int64_t x, y;
	uint64_t next_ms;
};

static inline int motion_timeout(const struct mouse_motion *m, uint64_t now, int timeout)
{
	if (!m->x && !m->y)
		return timeout;
	if (now >= m->next_ms)
		return 0;
	uint64_t left = m->next_ms - now;
	return left < (uint64_t)timeout ? (int)left : timeout;
}

static inline int32_t motion_part(int64_t n)
{
	return n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : (int32_t)n;
}

/* A virtio event has a signed 32-bit value. Split exceptional sums
 * so overflow can't reverse the pointer. */
static inline void motion_emit(struct virtio_input *mouse, int64_t x, int64_t y, bool sync)
{
	while (x || y) {
		int32_t dx = motion_part(x), dy = motion_part(y);

		if (dx)
			virtio_input_event(mouse, EV_REL, REL_X, (uint32_t)dx);
		if (dy)
			virtio_input_event(mouse, EV_REL, REL_Y, (uint32_t)dy);
		x -= dx;
		y -= dy;
		if (sync || x || y)
			virtio_input_event(mouse, EV_SYN, SYN_REPORT, 0);
	}
}

static inline void motion_flush(struct mouse_motion *m, struct virtio_input *mouse, uint64_t now)
{
	if (!m->x && !m->y)
		return;
	motion_emit(mouse, m->x, m->y, true);
	m->x = m->y = 0;
	m->next_ms = now + MOTION_INTERVAL_MS;
}

/* Pass only X/Y, wheel, button and SYN_REPORT events here. A button or
 * wheel keeps its whole report and the ordering with earlier motion. */
static inline void motion_event(struct mouse_motion *m, struct mouse_report *r,
				struct virtio_input *mouse, const struct input_event *ev,
				uint64_t now)
{
	if (ev->type == EV_SYN) {
		if (r->direct) {
			virtio_input_event(mouse, EV_SYN, SYN_REPORT, 0);
		} else {
			m->x += r->x;
			m->y += r->y;
			if (now >= m->next_ms)
				motion_flush(m, mouse, now);
		}
		*r = (struct mouse_report){ 0 };
	} else if (!r->direct && ev->type == EV_REL && ev->code == REL_X) {
		r->x += ev->value;
	} else if (!r->direct && ev->type == EV_REL && ev->code == REL_Y) {
		r->y += ev->value;
	} else {
		if (!r->direct) {
			motion_flush(m, mouse, now);
			motion_emit(mouse, r->x, r->y, false);
			r->direct = true;
		}
		virtio_input_event(mouse, ev->type, ev->code, (uint32_t)ev->value);
	}
}
#endif
