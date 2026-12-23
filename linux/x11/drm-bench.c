/* Measure the KV260 simpledrm shadow buffer at the guest desktop's
 * native resolution. Run in a console-only guest, with X stopped. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

enum { W = 1024, H = 768 };

static void fail(const char *what)
{
	perror(what);
	exit(1);
}

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		fail("clock_gettime");
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void update(int fd, uint32_t fb, drmModeClip clip, unsigned repeats)
{
	unsigned long long best = ~0ULL;
	for (unsigned sample = 0; sample < 4; sample++) {
		unsigned long long start = now();
		for (unsigned i = 0; i < repeats; i++)
			if (drmModeDirtyFB(fd, fb, &clip, 1))
				fail("drmModeDirtyFB");
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < best)
			best = elapsed;
	}
	printf("drm-bench %ux%u at (%u,%u), %u calls, %llu ns\n",
	       clip.x2 - clip.x1, clip.y2 - clip.y1, clip.x1, clip.y1,
	       repeats, best);
}

int main(int argc, char **argv)
{
	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--wait"))) {
		fprintf(stderr, "usage: %s [--wait]\n", argv[0]);
		return 1;
	}
	int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0)
		fail("card0");
	drmModeResPtr res = drmModeGetResources(fd);
	if (!res)
		fail("drmModeGetResources");
	if (res->count_crtcs != 1 || res->count_connectors != 1) {
		fprintf(stderr, "expected one simpledrm CRTC and connector\n");
		return 1;
	}
	drmModeConnectorPtr c = drmModeGetConnector(fd, res->connectors[0]);
	if (!c)
		fail("drmModeGetConnector");
	if (c->count_modes < 1 || c->modes[0].hdisplay != W ||
	    c->modes[0].vdisplay != H) {
		fprintf(stderr, "expected the %dx%d simpledrm mode\n", W, H);
		return 1;
	}

	uint32_t fb, handles[4] = {0}, strides[4] = {0}, offsets[4] = {0};
	uint64_t size, offset;
	if (drmModeCreateDumbBuffer(fd, W, H, 16, 0, handles, strides, &size))
		fail("drmModeCreateDumbBuffer");
	if (strides[0] < 2 * W || size < (uint64_t)strides[0] * H || size > SIZE_MAX) {
		fprintf(stderr, "invalid DRM buffer extent\n");
		return 1;
	}
	if (drmModeAddFB2(fd, W, H, DRM_FORMAT_RGB565, handles, strides,
			  offsets, &fb, 0))
		fail("drmModeAddFB2");
	if (drmModeMapDumbBuffer(fd, handles[0], &offset))
		fail("drmModeMapDumbBuffer");
	unsigned char *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED,
				  fd, offset);
	if (mem == MAP_FAILED)
		fail("mmap");
	memset(mem, 0, size);
	if (drmModeSetCrtc(fd, res->crtcs[0], fb, 0, 0, &c->connector_id, 1, c->modes))
		fail("drmModeSetCrtc");
	for (unsigned y = 0; y < H; y++) {
		uint16_t *row = (uint16_t *)(mem + y * strides[0]);
		for (unsigned x = 0; x < W; x++)
			row[x] = (uint16_t)(x * 37 + y * 0x53fU);
	}
	update(fd, fb, (drmModeClip){0, 0, W, H}, 1);
	/* Filling the entire shadow makes a missed or oversized damage
	 * rectangle visible in a snapshot of the scanout buffer. */
	memset(mem, 0xa5, size);
	update(fd, fb, (drmModeClip){64, 80, 320, 176}, 4);
	memset(mem, 0x5a, size);
	update(fd, fb, (drmModeClip){65, 80, 321, 176}, 4);
	if (argc == 2) {
		puts("drm-bench ready");
		fflush(stdout);
		(void)getchar();
	}
	munmap(mem, size);
	if (drmModeRmFB(fd, fb) || drmModeDestroyDumbBuffer(fd, handles[0]))
		fail("cleanup");
	drmModeFreeConnector(c);
	drmModeFreeResources(res);
	close(fd);
	return 0;
}
