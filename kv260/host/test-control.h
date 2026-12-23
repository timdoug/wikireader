/* Host control FIFO shared by wremu-kv260 and the Verilator machine. */
#ifndef KV260_TEST_CONTROL_H
#define KV260_TEST_CONTROL_H

#include <stdio.h>
#include <unistd.h>
#include "c33linux.h"
#include "../virtio/virtio.h"

/* The framebuffer as a binary PPM, each r5g6b5 channel widened to 8 bits. */
static bool save_framebuffer(const char *path, const uint8_t *fb)
{
	static uint8_t row[C33_FB_WIDTH * 3];
	FILE *f = fopen(path, "wb");
	bool ok;

	if (!f)
		return false;
	fprintf(f, "P6\n%d %d\n255\n", C33_FB_WIDTH, C33_FB_HEIGHT);
	for (int y = 0; y < C33_FB_HEIGHT; y++) {
		for (int x = 0; x < C33_FB_WIDTH; x++) {
			const uint8_t *q = fb + y * C33_FB_STRIDE + x * 2;
			unsigned v = q[0] | q[1] << 8;
			unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;

			row[x * 3] = (uint8_t)(r << 3 | r >> 2);
			row[x * 3 + 1] = (uint8_t)(g << 2 | g >> 4);
			row[x * 3 + 2] = (uint8_t)(b << 3 | b >> 2);
		}
		fwrite(row, 1, sizeof row, f);
	}
	ok = !ferror(f);
	return fclose(f) == 0 && ok;
}

/*
 * The control channel (-i), a FIFO of lines:
 *
 *   k TYPE CODE VALUE   an input event from the virtio keyboard
 *   m TYPE CODE VALUE   an input event from the virtio mouse
 *   s FILE              the framebuffer saved to FILE as a PPM
 *
 * TYPE, CODE and VALUE are Linux input event numbers in decimal; a report
 * ends with the event 0 0 0 (EV_SYN). Each command is acknowledged on
 * stderr.
 */
struct kv_control {
	struct virtio_input *keyboard, *mouse;
	const uint8_t *(*framebuffer)(uint32_t);
	uint32_t offset;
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

		if (save_framebuffer(path, ctl->framebuffer(ctl->offset)))
			fprintf(stderr, "kv260: control: saved %s\n", path);
		else
			fprintf(stderr, "kv260: control: cannot save %s\n",
				path);
	} else {
		fprintf(stderr, "kv260: control: unknown command: %s\n", line);
	}
}

static void control_poll(const struct kv_control *ctl, int fd)
{
	static char line[4096];
	static size_t len;
	char buf[512];
	ssize_t n;

	while ((n = read(fd, buf, sizeof buf)) > 0) {
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] == '\n') {
				if (len && len < sizeof line) {
					line[len] = 0;
					control_command(ctl, line);
				}
				len = 0;
			} else if (len < sizeof line) {
				line[len++] = buf[i];
			}
		}
	}
}

#endif
