/* Exercise input FIFO timing and screenshots independently of the guest. */
#include <assert.h>
#include <fcntl.h>
#include <string.h>

#include "test-control.h"

static struct virtio_input keyboard, mouse;
static unsigned received;

void virtio_input_event(struct virtio_input *in, uint16_t type, uint16_t code, uint32_t value)
{
	switch (++received) {
	case 1: assert(in == &keyboard && type == 1 && code == 30 && value == 1); break;
	case 2: assert(in == &mouse && type == 2 && code == 0 && value == (uint32_t)-7); break;
	case 3: assert(in == &mouse && !type && !code && !value); break;
	case 4: assert(in == &mouse && type == 1 && code == 272 && !value); break;
	case 5: assert(in == &keyboard && type == 1 && code == 30 && !value); break;
	default: assert(0);
	}
}

static void send_lines(int fd, const char *s)
{
	size_t n = strlen(s);

	assert(write(fd, s, n) == (ssize_t)n);
}

static void screenshot(const struct c33_video *video, unsigned width, unsigned height)
{
	size_t pixels = width * height;
	uint8_t *fb = calloc(pixels, 2);
	FILE *file = tmpfile();
	unsigned w, h;
	assert(fb && file);
	fb[0] = 0x1f; /* blue */
	fb[2 * width] = 0xe0;
	fb[2 * width + 1] = 0x07; /* green on the second row */
	fb[2 * pixels - 1] = 0xf8; /* red at bottom right */
	assert(write_ppm(file, fb, video));
	free(fb);
	rewind(file);
	assert(fscanf(file, "P6\n%u %u\n255", &w, &h) == 2 && w == width && h == height);
	assert(fgetc(file) == '\n');
	long start = ftell(file);
	assert(fgetc(file) == 0 && fgetc(file) == 0 && fgetc(file) == 255);
	assert(fseek(file, start + width * 3, SEEK_SET) == 0);
	assert(fgetc(file) == 0 && fgetc(file) == 255 && fgetc(file) == 0);
	assert(fseek(file, start + (long)(pixels - 1) * 3, SEEK_SET) == 0);
	assert(fgetc(file) == 255 && fgetc(file) == 0 && fgetc(file) == 0);
	assert(fgetc(file) == EOF && feof(file));
	fclose(file);
}

int main(void)
{
	struct control_stream stream = { 0 };
	const struct kv_control ctl = { &keyboard, &mouse, NULL, 0, NULL };
	int fd[2];

	assert(pipe(fd) == 0);
	assert(fcntl(fd[0], F_SETFL, O_NONBLOCK) == 0);
	send_lines(fd[1], "k 1 30 1\nd 80");
	control_poll(&ctl, &stream, fd[0], 50);
	assert(received == 1 && !stream.due_us);
	send_lines(fd[1], "00\nm 2 0 -7\nm 0 0 0\nd 8000\nm 1 272 0\n");
	control_poll(&ctl, &stream, fd[0], 100);
	assert(received == 1 && stream.due_us == 8100);
	control_poll(&ctl, &stream, fd[0], 8099);
	assert(received == 1);
	/* The next deadline mustn't drift when the host polls late. */
	control_poll(&ctl, &stream, fd[0], 8140);
	assert(received == 3 && stream.due_us == 16100);
	control_poll(&ctl, &stream, fd[0], 16100);
	assert(received == 4 && !stream.due_us);
	/* Resume in the middle of a command split by the read buffer. */
	char pad[sizeof stream.buf - 2];

	memset(pad, '\n', sizeof pad);
	assert(write(fd[1], pad, sizeof pad) == sizeof pad);
	send_lines(fd[1], "d 25\nd 0\nd 25\nk 1 30 0\n");
	control_poll(&ctl, &stream, fd[0], 20000);
	assert(received == 4 && stream.due_us == 20025);
	control_poll(&ctl, &stream, fd[0], 20100);
	assert(received == 5 && !stream.due_us);
	close(fd[0]);
	close(fd[1]);
	puts("Timed keyboard and mouse FIFO passed");
	const struct c33_video hd = C33_VIDEO_HD;
	screenshot(NULL, 1024, 768);
	screenshot(&hd, 1920, 1080);
	puts("XGA and 1080p screenshots passed");
	return 0;
}
