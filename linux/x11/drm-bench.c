/* Measure simpledrm updates on the KV260 with X stopped. --present
 * includes drawing from a pixmap. --direct draws the same pixmap
 * straight to the optional write-through scanout object. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

enum { W = 1024, H = 768 };
#define DRM_IOCTL_C33_SCANOUT DRM_IOWR(DRM_COMMAND_BASE, struct drm_mode_create_dumb)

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

static void reject(int fd, struct drm_mode_create_dumb arg, int error)
{
	errno = 0;
	if (!drmIoctl(fd, DRM_IOCTL_C33_SCANOUT, &arg) || errno != error) {
		fprintf(stderr, "scanout expected errno %d, got %d\n", error, errno);
		exit(1);
	}
}

static struct drm_mode_create_dumb scanout(int fd)
{
	struct drm_mode_create_dumb arg = { .width = W, .height = H, .bpp = 16 };
	int other = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (other < 0)
		fail("second open");
	reject(other, arg, EACCES);
	close(other);
	struct drm_mode_create_dumb bad = arg;
	bad.width--;
	reject(fd, bad, EINVAL);
	bad = arg;
	bad.bpp = 32;
	reject(fd, bad, EINVAL);
	bad = arg;
	bad.flags = 1;
	reject(fd, bad, EINVAL);
	if (drmIoctl(fd, DRM_IOCTL_C33_SCANOUT, &arg))
		fail("acquire scanout");
	reject(fd, arg, EBUSY);
	if (arg.pitch != 2 * W || arg.size != 2 * W * H) {
		fprintf(stderr, "unexpected scanout extent\n");
		exit(1);
	}
	return arg;
}

static void present(int fd, uint32_t fb, unsigned char *mem, unsigned stride,
		    const unsigned char *image, drmModeClip clip, int direct)
{
	unsigned long long best = ~0ULL;
	unsigned width = clip.x2 - clip.x1, height = clip.y2 - clip.y1;
	for (unsigned sample = 0; sample < 4; sample++) {
		unsigned long long start = now();
		for (unsigned y = 0; y < height; y++)
			memcpy(mem + (clip.y1 + y) * stride + 2 * clip.x1,
			       image + y * 2 * W, 2 * width);
		if (drmModeDirtyFB(fd, fb, &clip, 1))
			fail("present");
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < best)
			best = elapsed;
	}
	for (unsigned y = 0; y < height; y++)
		if (memcmp(mem + (clip.y1 + y) * stride + 2 * clip.x1,
		           image + y * 2 * W, 2 * width)) {
			fprintf(stderr, "present mismatch at row %u\n", y);
			exit(1);
		}
	printf("drm-present %s %ux%u at (%u,%u), %llu ns\n",
	       direct ? "direct" : "shadow", width, height, clip.x1, clip.y1, best);
}

int main(int argc, char **argv)
{
	int wait = 0, direct = 0, draw = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--wait"))
			wait = 1;
		else if (!strcmp(argv[i], "--direct"))
			direct = draw = 1;
		else if (!strcmp(argv[i], "--present"))
			draw = 1;
		else {
			fprintf(stderr, "usage: %s [--wait] [--present] [--direct]\n", argv[0]);
			return 1;
		}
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
	if (direct) {
		struct drm_mode_create_dumb arg = scanout(fd);
		handles[0] = arg.handle;
		strides[0] = arg.pitch;
		size = arg.size;
	} else if (drmModeCreateDumbBuffer(fd, W, H, 16, 0, handles, strides, &size))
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
	if (direct && (mmap(NULL, size + 4096, PROT_READ, MAP_SHARED, fd, offset) != MAP_FAILED ||
		       mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, offset) != MAP_FAILED)) {
		fprintf(stderr, "unexpected scanout mapping\n");
		return 1;
	}
	unsigned char *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED,
				  fd, offset);
	if (mem == MAP_FAILED)
		fail("mmap");
	memset(mem, 0, size);
	if (drmModeSetCrtc(fd, res->crtcs[0], fb, 0, 0, &c->connector_id, 1, c->modes))
		fail("drmModeSetCrtc");
	if (draw) {
		uint16_t *image = malloc(2 * W * H);
		if (!image)
			fail("image");
		for (unsigned i = 0; i < W * H; i++)
			image[i] = (uint16_t)(i * 17 + (i >> 10));
		const drmModeClip rects[] = {
			{0, 0, W, H}, {40, 64, 980, 684}, {41, 64, 981, 684},
		};
		for (unsigned i = 0; i < sizeof rects / sizeof rects[0]; i++)
			present(fd, fb, mem, strides[0], (unsigned char *)image, rects[i], direct);
		free(image);
	}
	for (unsigned y = 0; y < H; y++) {
		uint16_t *row = (uint16_t *)(mem + y * strides[0]);
		for (unsigned x = 0; x < W; x++)
			row[x] = (uint16_t)(x * 37 + y * 0x53fU);
	}
	update(fd, fb, (drmModeClip){0, 0, W, H}, 1);
	if (direct) {
		/* The same image must reach scanout without a dirty ioctl. */
		for (unsigned y = 80; y < 176; y++) {
			memset(mem + y * strides[0] + 64 * 2, 0xa5, 256 * 2);
			memset(mem + y * strides[0] + 65 * 2, 0x5a, 256 * 2);
		}
	} else {
		/* Expose a missed or oversized damage rectangle in the snapshot. */
		memset(mem, 0xa5, size);
		update(fd, fb, (drmModeClip){64, 80, 320, 176}, 4);
		memset(mem, 0x5a, size);
		update(fd, fb, (drmModeClip){65, 80, 321, 176}, 4);
	}
	if (wait) {
		puts("drm-bench ready");
		fflush(stdout);
		(void)getchar();
	}
	if (drmModeRmFB(fd, fb) || drmModeDestroyDumbBuffer(fd, handles[0]))
		fail("cleanup");
	if (direct) {
		struct drm_mode_create_dumb arg = { .width = W, .height = H, .bpp = 16 };
		reject(fd, arg, EBUSY);
	}
	if (munmap(mem, size))
		fail("munmap");
	if (direct) {
		struct drm_mode_create_dumb arg = scanout(fd);
		if (drmModeDestroyDumbBuffer(fd, arg.handle))
			fail("release scanout");
		puts("scanout access and lifetime checks passed");
	}
	drmModeFreeConnector(c);
	drmModeFreeResources(res);
	close(fd);
	return 0;
}
