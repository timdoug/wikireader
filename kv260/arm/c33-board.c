/*
 * The board display and input of c33-linuxd -o.
 *
 * The guest framebuffer is exported from the machine device as a dma-buf
 * (driver/wikireader-kv260.h) and imported into the DRM device of the PS
 * display controller, which scans it out of guest RAM at the refresh rate
 * of the output; the fabric writes the framebuffer through to memory, so
 * the controller reads every store of the guest. The controller's graphics
 * layer reads the packed 32-bit image directly. The driver sets a global
 * alpha, so the unused byte of a pixel has no effect.
 *
 * Every keyboard and mouse under /dev/input is grabbed, so the events
 * reach only c33-linuxd, and passed to the virtio keyboard and the
 * relative virtio mouse. Held keys are not passed on
 * repeat: the guest repeats them itself.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "c33-board.h"
#include "c33-motion.h"
#include "c33linux.h"
#include "wikireader-kv260.h"

static int drm = -1;
static uint32_t fb_id, connector_id;
static drmModeCrtcPtr saved_crtc;

/* CTA-861 VIC 16. The carrier can report a connected sink without an
 * EDID, in which case DRM lists only low-resolution fallback modes. */
static const drmModeModeInfo hd60 = {
	.clock = 148500, .hdisplay = 1920, .hsync_start = 2008, .hsync_end = 2052, .htotal = 2200,
	.vdisplay = 1080, .vsync_start = 1084, .vsync_end = 1089, .vtotal = 1125, .vrefresh = 60,
	.flags = DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC,
	.type = DRM_MODE_TYPE_USERDEF, .name = "1920x1080",
};

static const drmModeModeInfo *find_mode(const drmModeConnector *c, const struct c33_video *video)
{
	const drmModeModeInfo *best = NULL;

	for (int i = 0; i < c->count_modes; i++) {
		const drmModeModeInfo *m = &c->modes[i];

		if (m->hdisplay != video->width || m->vdisplay != video->height ||
		    (m->flags & DRM_MODE_FLAG_INTERLACE))
			continue;
		if (m->vrefresh == 60)
			return m;
		if (!best || (m->type & DRM_MODE_TYPE_PREFERRED))
			best = m;
	}
	if (!best && video->width == hd60.hdisplay && video->height == hd60.vdisplay)
		return &hd60;
	return best;
}

/* The CRTC driving the connector now, or the first one that can. */
static uint32_t find_crtc(const drmModeRes *res, const drmModeConnector *c)
{
	drmModeEncoderPtr e = c->encoder_id ? drmModeGetEncoder(drm, c->encoder_id) : NULL;
	uint32_t crtc = 0;

	if (e) {
		crtc = e->crtc_id;
		drmModeFreeEncoder(e);
		if (crtc)
			return crtc;
	}
	for (int i = 0; i < c->count_encoders && !crtc; i++) {
		e = drmModeGetEncoder(drm, c->encoders[i]);
		if (!e)
			continue;
		for (int j = 0; j < res->count_crtcs; j++)
			if (e->possible_crtcs & (1u << j)) {
				crtc = res->crtcs[j];
				break;
			}
		drmModeFreeEncoder(e);
	}
	return crtc;
}

bool board_display_open(const char *path, int machine, uint32_t offset, const struct c33_video *video,
			char *err, size_t errlen)
{
	struct wikireader_dmabuf ex = { .offset = offset, .size = video->reserved };
	uint32_t handle, handles[4] = { 0 }, pitches[4] = { video->width * 4 }, offsets[4] = { 0 };
	drmModeModeInfo mode;
	drmModeRes *res;
	uint32_t crtc = 0;

	drm = open(path, O_RDWR | O_CLOEXEC);
	if (drm < 0) {
		snprintf(err, errlen, "%s: %s", path, strerror(errno));
		return false;
	}
	if (ioctl(machine, WIKIREADER_IOC_DMABUF, &ex) < 0) {
		snprintf(err, errlen, "exporting the framebuffer: %s", strerror(errno));
		return false;
	}
	if (drmPrimeFDToHandle(drm, ex.fd, &handle) < 0) {
		snprintf(err, errlen, "importing the framebuffer into %s: %s", path, strerror(errno));
		close(ex.fd);
		return false;
	}
	close(ex.fd);
	handles[0] = handle;
	if (drmModeAddFB2(drm, video->width, video->height, DRM_FORMAT_ARGB8888, handles, pitches,
			  offsets, &fb_id, 0) < 0) {
		snprintf(err, errlen, "adding the framebuffer: %s", strerror(errno));
		return false;
	}

	res = drmModeGetResources(drm);
	if (!res) {
		snprintf(err, errlen, "%s: %s", path, strerror(errno));
		return false;
	}
	for (int i = 0; i < res->count_connectors && !crtc; i++) {
		drmModeConnectorPtr c = drmModeGetConnector(drm, res->connectors[i]);
		const drmModeModeInfo *m;

		if (!c)
			continue;
		if (c->connection == DRM_MODE_CONNECTED && (m = find_mode(c, video))) {
			crtc = find_crtc(res, c);
			connector_id = c->connector_id;
			mode = *m;
		}
		drmModeFreeConnector(c);
	}
	drmModeFreeResources(res);
	if (!crtc) {
		snprintf(err, errlen, "couldn't find a connected %ux%u output on %s",
			 video->width, video->height, path);
		return false;
	}
	saved_crtc = drmModeGetCrtc(drm, crtc);
	if (drmModeSetCrtc(drm, crtc, fb_id, 0, 0, &connector_id, 1, &mode) < 0) {
		snprintf(err, errlen, "setting %s: %s", mode.name, strerror(errno));
		return false;
	}
	fprintf(stderr, "c33-linuxd: the framebuffer is on %s at %s, %u Hz\r\n", path, mode.name,
		mode.vrefresh);
	return true;
}

void board_display_close(void)
{
	if (drm < 0)
		return;
	if (saved_crtc && saved_crtc->mode_valid)
		drmModeSetCrtc(drm, saved_crtc->crtc_id, saved_crtc->buffer_id, saved_crtc->x,
			       saved_crtc->y, &connector_id, 1, &saved_crtc->mode);
	if (fb_id)
		drmModeRmFB(drm, fb_id);
	close(drm);
	drm = -1;
}

/* An open input device; both flags are set for a keyboard with a pointer. */
struct input {
	int fd;
	char path[280];
	bool keyboard, mouse;
	bool key_events;	/* sent since the last EV_SYN */
	struct mouse_report report;
};
static struct input inputs[BOARD_INPUTS];
static struct mouse_motion motion;
static unsigned ninputs;
static time_t last_scan;

#define BITS_LONG	(8 * sizeof(long))
#define BIT_SET(bits, n)	((bits)[(n) / BITS_LONG] >> ((n) % BITS_LONG) & 1)

static void open_input(const char *path)
{
	unsigned long keys[KEY_CNT / BITS_LONG + 1] = { 0 }, rel[REL_CNT / BITS_LONG + 1] = { 0 };
	struct input *in = &inputs[ninputs];
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0)
		return;
	ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
	ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
	in->keyboard = BIT_SET(keys, KEY_A) && BIT_SET(keys, KEY_Z);
	in->mouse = BIT_SET(rel, REL_X) && BIT_SET(rel, REL_Y) && BIT_SET(keys, BTN_LEFT);
	if ((!in->keyboard && !in->mouse) || ioctl(fd, EVIOCGRAB, 1) < 0) {
		close(fd);
		return;
	}
	in->fd = fd;
	in->key_events = false;
	in->report = (struct mouse_report){ 0 };
	snprintf(in->path, sizeof in->path, "%s", path);
	ninputs++;
	char name[64] = "";

	ioctl(fd, EVIOCGNAME(sizeof name), name);
	fprintf(stderr, "c33-linuxd: %s, %s, is the virtio %s\r\n", path, name,
		in->keyboard && in->mouse ? "keyboard and mouse" : in->keyboard ? "keyboard" : "mouse");
}

unsigned board_input_scan(void)
{
	time_t now = time(NULL);
	struct dirent *d;
	DIR *dir;

	if (now == last_scan)
		return ninputs;
	last_scan = now;
	dir = opendir("/dev/input");
	if (!dir)
		return ninputs;
	while ((d = readdir(dir)) && ninputs < BOARD_INPUTS) {
		char path[280];
		bool open_already = false;

		if (strncmp(d->d_name, "event", 5))
			continue;
		snprintf(path, sizeof path, "/dev/input/%s", d->d_name);
		for (unsigned i = 0; i < ninputs; i++)
			open_already |= !strcmp(inputs[i].path, path);
		if (!open_already)
			open_input(path);
	}
	closedir(dir);
	return ninputs;
}

unsigned board_input_pollfds(struct pollfd *p)
{
	for (unsigned i = 0; i < ninputs; i++)
		p[i] = (struct pollfd){ .fd = inputs[i].fd, .events = POLLIN };
	return ninputs;
}

int board_input_timeout(uint64_t now, int timeout)
{
	return motion_timeout(&motion, now, timeout);
}

static void pass_event(struct input *in, const struct input_event *ev, uint64_t now,
		       struct virtio_input *keyboard, struct virtio_input *mouse)
{
	switch (ev->type) {
	case EV_SYN:
		if (ev->code != SYN_REPORT)
			break;
		if (in->key_events)
			virtio_input_event(keyboard, EV_SYN, SYN_REPORT, 0);
		if (in->mouse)
			motion_event(&motion, &in->report, mouse, ev, now);
		in->key_events = false;
		break;
	case EV_KEY:
		if (ev->value == 2)
			break;
		if (ev->code >= BTN_MOUSE && ev->code < BTN_JOYSTICK) {
			if (in->mouse)
				motion_event(&motion, &in->report, mouse, ev, now);
		} else if (in->keyboard) {
			motion_flush(&motion, mouse, now);
			virtio_input_event(keyboard, EV_KEY, ev->code, (uint32_t)ev->value);
			in->key_events = true;
		}
		break;
	case EV_REL:
		if (in->mouse && (ev->code == REL_X || ev->code == REL_Y || ev->code == REL_WHEEL))
			motion_event(&motion, &in->report, mouse, ev, now);
		break;
	}
}

void board_input_service(const struct pollfd *p, unsigned n, uint64_t now,
			 struct virtio_input *keyboard, struct virtio_input *mouse)
{
	for (unsigned i = n; i-- > 0;) {
		struct input *in = &inputs[i];
		struct input_event ev[64];
		ssize_t got;

		if (!(p[i].revents & (POLLIN | POLLERR | POLLHUP)))
			continue;
		while ((got = read(in->fd, ev, sizeof ev)) > 0)
			for (size_t k = 0; k < (size_t)got / sizeof ev[0]; k++)
				pass_event(in, &ev[k], now, keyboard, mouse);
		if (got < 0 && errno != EAGAIN && errno != EINTR) {
			/* Unplugged: the last open device moves into the slot. */
			close(in->fd);
			*in = inputs[--ninputs];
		}
	}
	if (now >= motion.next_ms)
		motion_flush(&motion, mouse, now);
}
