/* Host control FIFO shared by wremu-kv260 and the Verilator machine. */
#ifndef KV260_TEST_CONTROL_H
#define KV260_TEST_CONTROL_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "c33linux.h"
#include "../virtio/virtio.h"

/* The framebuffer as a binary PPM, each r5g6b5 channel widened to 8 bits. */
static bool write_ppm(FILE *f, const uint8_t *fb, const struct c33_video *video)
{
	static const struct c33_video xga = C33_VIDEO_XGA;
	if (!video)
		video = &xga;
	size_t bytes = (size_t)video->width * 3;
	uint8_t *row = (uint8_t *)malloc(bytes);
	if (!row)
		return false;
	fprintf(f, "P6\n%u %u\n255\n", video->width, video->height);
	for (unsigned y = 0; y < video->height; y++) {
		for (unsigned x = 0; x < video->width; x++) {
			const uint8_t *q = fb + (y * video->width + x) * 2;
			unsigned v = q[0] | q[1] << 8;
			unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;

			row[x * 3] = (uint8_t)(r << 3 | r >> 2);
			row[x * 3 + 1] = (uint8_t)(g << 2 | g >> 4);
			row[x * 3 + 2] = (uint8_t)(b << 3 | b >> 2);
		}
		if (fwrite(row, 1, bytes, f) != bytes) {
			free(row);
			return false;
		}
	}
	free(row);
	return !ferror(f);
}

static bool save_framebuffer(const char *path, const uint8_t *fb, const struct c33_video *video)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	bool ok = write_ppm(f, fb, video);
	return fclose(f) == 0 && ok;
}

/*
 * The control channel (-i), a FIFO of lines:
 *
 *   k TYPE CODE VALUE   an input event from the virtio keyboard
 *   m TYPE CODE VALUE   an input event from the virtio mouse
 *   s FILE              the framebuffer saved to FILE as a PPM
 *   d USEC              delay the following commands in machine time
 *
 * TYPE, CODE and VALUE are Linux input event numbers in decimal; a report
 * ends with the event 0 0 0 (EV_SYN). Input events and screenshots are
 * acknowledged on stderr. Delays accumulate within a buffered sequence
 * so polling jitter doesn't slow down a replay.
 */
struct kv_control {
	struct virtio_input *keyboard, *mouse;
	const uint8_t *(*framebuffer)(uint32_t);
	uint32_t offset;
	const struct c33_video *video;
};

static void control_command(const struct kv_control *ctl, const char *line)
{
	unsigned type, code;
	long value;
	char device;

	if (sscanf(line, "%c %u %u %ld", &device, &type, &code, &value) == 4 &&
	    (device == 'k' || device == 'm')) {
		virtio_input_event(device == 'k' ? ctl->keyboard : ctl->mouse,
				   (uint16_t)type, (uint16_t)code,
				   (uint32_t)value);
		fprintf(stderr, "kv260: control: %s\n", line);
	} else if (line[0] == 's' && line[1] == ' ' && line[2]) {
		const char *path = line + 2;

		if (save_framebuffer(path, ctl->framebuffer(ctl->offset), ctl->video))
			fprintf(stderr, "kv260: control: saved %s\n", path);
		else
			fprintf(stderr, "kv260: control: cannot save %s\n",
				path);
	} else {
		fprintf(stderr, "kv260: control: unknown command: %s\n", line);
	}
}

struct control_stream {
	uint64_t due_us;
	char line[4096];
	size_t len, pos, end;
	char buf[512];
};

/* The fd is nonblocking. A deadline can leave complete commands in buf
 * even after the last byte has been read from the FIFO. */
static void control_poll(const struct kv_control *ctl, struct control_stream *s,
			 int fd, uint64_t now_us)
{
	uint64_t due = s->due_us ? s->due_us : now_us;

	if (now_us < due)
		return;
	s->due_us = 0;
	for (;;) {
		if (s->pos == s->end) {
			ssize_t n = read(fd, s->buf, sizeof s->buf);

			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return;
			s->pos = 0;
			s->end = (size_t)n;
		}
		char c = s->buf[s->pos++];

		if (c != '\n') {
			if (s->len < sizeof s->line)
				s->line[s->len++] = c;
			continue;
		}
		size_t len = s->len;

		s->len = 0;
		if (!len || len >= sizeof s->line)
			continue;
		s->line[len] = 0;
		if (s->line[0] == 'd' && s->line[1] == ' ' &&
		    s->line[2] >= '0' && s->line[2] <= '9') {
			char *end;

			errno = 0;
			unsigned long delay = strtoul(s->line + 2, &end, 10);

			if (!errno && !*end && delay <= UINT32_MAX && UINT64_MAX - due >= delay) {
				due += delay;
				if (due > now_us) {
					s->due_us = due;
					return;
				}
				continue;
			}
		}
		control_command(ctl, s->line);
	}
}

#endif
