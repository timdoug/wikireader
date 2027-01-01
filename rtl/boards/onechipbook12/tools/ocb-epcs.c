/*
 * Read and write the OneChipBook-12's EPCS4 configuration flash through a
 * USB-Blaster (or a clone with the same FT245 + CPLD protocol) on the
 * board's active serial header.
 *
 *   ocb-epcs id
 *   ocb-epcs read FILE                  the whole 512 KB
 *   ocb-epcs write FILE OFFSET          erase, program and verify
 *   ocb-epcs program BITSTREAM.rpd FLASH.rom
 *
 * "program" writes the FPGA bitstream (Quartus raw programming data, as
 * board.sh makes it) at offset 0 and the 64 KB WikiReader boot flash at
 * 0x70000, the offset epcs_flash.sv reads. An .rpd file holds each byte least
 * significant bit first and the EPCS shifts out the most significant bit
 * first, so the bitstream bytes are reversed. The boot flash, "read" and
 * "write" use plain EPCS byte order.
 *
 * While the tool runs, nCONFIG is held low, so the FPGA leaves the EPCS
 * pins alone, and nCE high. Releasing nCONFIG reconfigures the FPGA from the
 * EPCS. That happens on every exit, including errors and Ctrl-C.
 *
 * Build: cc -O2 -o ocb-epcs ocb-epcs.c $(pkg-config --cflags --libs libftdi1)
 */
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <ftdi.h>
#include <libusb.h>

enum {
	DCLK = 0x01,     /* TCK in JTAG mode */
	NCONFIG = 0x02,  /* TMS */
	NCE = 0x04,
	NCS = 0x08,
	ASDI = 0x10,     /* TDI */
	LED = 0x20,
	READ = 0x40,     /* with SHIFT, return the bytes shifted in */
	SHIFT = 0x80,    /* the next (byte & 0x3f) bytes are shifted out on TDI */
};

#define EPCS_SIZE (512u * 1024)
#define SECTOR (64u * 1024)
#define PAGE 256u
#define FLASH_OFFSET 0x70000u

static struct ftdi_context *ftdi;
static uint8_t out[1 << 16];
static size_t used;

static volatile sig_atomic_t interrupted;

static void on_signal(int number)
{
	(void)number;
	interrupted = 1;
}

/*
 * Runs at exit. An interrupted transfer can leave the cable in shift mode, so
 * as many idle bytes as one shift can hold come before the release.
 */
static void release_fpga(void)
{
	uint8_t bytes[65];
	memset(bytes, LED | NCE | NCS, 63);
	bytes[63] = LED | NCONFIG | NCS;
	bytes[64] = NCONFIG | NCS;
	ftdi_write_data(ftdi, bytes, sizeof bytes);
	ftdi_usb_close(ftdi);
	ftdi_free(ftdi);
}

static void die(const char *what)
{
	fprintf(stderr, "ocb-epcs: %s%s%s\n", what, ftdi ? ": " : "",
		ftdi ? ftdi_get_error_string(ftdi) : "");
	exit(1);
}

static void stop_if_interrupted(void)
{
	if (interrupted) {
		fprintf(stderr, "\nocb-epcs: interrupted\n");
		exit(1);
	}
}

static void flush(void)
{
	stop_if_interrupted();
	size_t done = 0;
	while (done < used) {
		int n = ftdi_write_data(ftdi, out + done, (int)(used - done));
		if (n < 0)
			die("USB write failed");
		done += (size_t)n;
	}
	used = 0;
}

static void put(uint8_t byte)
{
	if (used == sizeof out)
		flush();
	out[used++] = byte;
}

/* Pins between transfers: the FPGA held in reset, the EPCS deselected. */
static const uint8_t idle = LED | NCE | NCS;
static const uint8_t selected = LED | NCE;

static uint8_t reverse(uint8_t b)
{
	b = (uint8_t)((b & 0xf0) >> 4 | (b & 0x0f) << 4);
	b = (uint8_t)((b & 0xcc) >> 2 | (b & 0x33) << 2);
	return (uint8_t)((b & 0xaa) >> 1 | (b & 0x55) << 1);
}

static void select_epcs(void)
{
	put(idle);
	put(selected);
}

static void deselect_epcs(void)
{
	put(selected);
	put(idle);
}

/*
 * Bytes out, most significant bit first. Byte shift mode shifts least
 * significant bit first, so each byte is reversed.
 */
static void send(const uint8_t *data, size_t length)
{
	while (length) {
		size_t n = length > 63 ? 63 : length;
		put((uint8_t)(SHIFT | n));
		for (size_t i = 0; i < n; i++)
			put(reverse(data[i]));
		data += n;
		length -= n;
	}
	put(selected);
}

/*
 * Bytes in. With nCS low, byte shift mode samples DATAOUT before each rising
 * DCLK and returns one byte for each byte shifted. Requests are queued while
 * a transfer in the background takes the replies. The cable stops accepting
 * requests while its reply buffer is full, as an FT245 does.
 */
#define BLOCK (16u * 1024)
#define REPLY_SECONDS 5

static void collect_block(uint8_t *data, size_t length)
{
	struct ftdi_transfer_control *replies;
	struct timeval tick = {0, 100000};
	time_t limit = time(NULL) + REPLY_SECONDS;

	stop_if_interrupted();
	replies = ftdi_read_data_submit(ftdi, data, (int)length);
	if (!replies)
		die("USB read failed");
	for (size_t left = length; left;) {
		size_t n = left > 63 ? 63 : left;
		put((uint8_t)(SHIFT | READ | n));
		for (size_t i = 0; i < n; i++)
			put(0);
		left -= n;
	}
	flush();
	while (!replies->completed && time(NULL) <= limit)
		libusb_handle_events_timeout_completed(ftdi->usb_ctx, &tick, &replies->completed);
	if (!replies->completed) {
		ftdi_transfer_data_cancel(replies, &tick);
		die("the cable lost replies or stopped");
	}
	if (ftdi_transfer_data_done(replies) != (int)length)
		die("USB read failed");
	for (size_t i = 0; i < length; i++)
		data[i] = reverse(data[i]);
}

static void collect(uint8_t *data, size_t length)
{
	while (length) {
		size_t n = length > BLOCK ? BLOCK : length;
		collect_block(data, n);
		data += n;
		length -= n;
	}
	put(selected);
}

static void command(const uint8_t *data, size_t length)
{
	select_epcs();
	send(data, length);
	deselect_epcs();
}

/* The EPCS repeats the status register for as long as it is selected. */
static void wait_ready(void)
{
	uint8_t c = 0x05, s[60];
	select_epcs();
	send(&c, 1);
	do
		collect(s, sizeof s);
	while (s[sizeof s - 1] & 1);
	deselect_epcs();
}

static void write_enable(void)
{
	uint8_t c = 0x06;
	command(&c, 1);
}

static uint8_t silicon_id(void)
{
	uint8_t c[4] = {0xab, 0, 0, 0}, id;
	select_epcs();
	send(c, sizeof c);
	collect(&id, 1);
	deselect_epcs();
	flush();
	return id;
}

static void read_epcs(uint32_t address, uint8_t *data, size_t length)
{
	uint8_t c[4] = {0x03, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address};
	select_epcs();
	send(c, sizeof c);
	collect(data, length);
	deselect_epcs();
	flush();
}

static void erase_sector(uint32_t address)
{
	uint8_t c[4] = {0xd8, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address};
	write_enable();
	command(c, sizeof c);
	wait_ready();
}

static void program_page(uint32_t address, const uint8_t *data)
{
	uint8_t c[4] = {0x02, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address};
	write_enable();
	select_epcs();
	send(c, sizeof c);
	send(data, PAGE);
	deselect_epcs();
	wait_ready();
}

enum sector_state { DIFFERENT, BLANK, SAME };

/* Compares a sector with the new data, up to the first block that differs. */
static enum sector_state compare_sector(uint32_t address, const uint8_t *data)
{
	static uint8_t now[BLOCK];
	int same = 1, blank = 1;
	/* A short first block, because most changed sectors differ there. */
	for (uint32_t p = 0, n = 1024; p < SECTOR && (same || blank); p += n, n = BLOCK) {
		if (n > SECTOR - p)
			n = SECTOR - p;
		read_epcs(address + p, now, n);
		same = same && !memcmp(now, data + p, n);
		for (size_t i = 0; i < n; i++)
			blank = blank && now[i] == 0xff;
	}
	return same ? SAME : blank ? BLANK : DIFFERENT;
}

/*
 * Erase and program [offset, offset + length), sector-aligned. Sectors that
 * already hold the data are kept, and blank ones are not erased. Every byte of
 * the range is compared with the EPCS once: kept sectors before the writes,
 * written sectors after them.
 */
static void write_epcs(uint32_t offset, const uint8_t *data, size_t length)
{
	static uint8_t check[SECTOR];
	int written[EPCS_SIZE / SECTOR] = {0};
	if (offset % SECTOR || length % SECTOR || offset + length > EPCS_SIZE) {
		fprintf(stderr, "ocb-epcs: writes cover whole 64 KB sectors inside 512 KB\n");
		exit(1);
	}
	for (uint32_t s = 0; s < length; s += SECTOR) {
		enum sector_state state = compare_sector(offset + s, data + s);
		if (state == SAME) {
			fprintf(stderr, "\rsector %u: same   ", (offset + s) / SECTOR);
			continue;
		}
		written[s / SECTOR] = 1;
		if (state == DIFFERENT) {
			fprintf(stderr, "\rsector %u: erase  ", (offset + s) / SECTOR);
			erase_sector(offset + s);
		}
		fprintf(stderr, "\rsector %u: program", (offset + s) / SECTOR);
		for (uint32_t p = 0; p < SECTOR; p += PAGE) {
			const uint8_t *page = data + s + p;
			size_t k = 0;
			while (k < PAGE && page[k] == 0xff)
				k++;
			if (k < PAGE)
				program_page(offset + s + p, page);
		}
	}
	for (uint32_t s = 0; s < length; s += SECTOR) {
		if (!written[s / SECTOR])
			continue;
		fprintf(stderr, "\rsector %u: verify ", (offset + s) / SECTOR);
		read_epcs(offset + s, check, SECTOR);
		for (size_t i = 0; i < SECTOR; i++)
			if (check[i] != data[s + i]) {
				fprintf(stderr, "\rocb-epcs: verify failed at 0x%05zx: wrote %02x, read %02x\n",
					offset + s + i, data[s + i], check[i]);
				exit(1);
			}
	}
	fprintf(stderr, "\rverified 0x%05x-0x%05zx\n", offset, offset + length - 1);
}

static size_t load(const char *path, uint8_t *data, size_t limit)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "ocb-epcs: %s: %s\n", path, strerror(errno));
		exit(1);
	}
	size_t n = fread(data, 1, limit, f);
	int extra = fgetc(f);
	fclose(f);
	if (extra != EOF) {
		fprintf(stderr, "ocb-epcs: %s is longer than %zu bytes\n", path, limit);
		exit(1);
	}
	return n;
}

static void usage(void)
{
	fprintf(stderr, "usage: ocb-epcs id\n"
			"       ocb-epcs read FILE\n"
			"       ocb-epcs write FILE OFFSET\n"
			"       ocb-epcs program BITSTREAM.rpd FLASH.rom\n");
	exit(2);
}

int main(int argc, char **argv)
{
	static uint8_t image[EPCS_SIZE];
	if (argc < 2)
		usage();

	ftdi = ftdi_new();
	if (!ftdi)
		die("libftdi initialization failed");
	if (ftdi_usb_open(ftdi, 0x09fb, 0x6001) < 0)
		die("USB-Blaster (09fb:6001) not found");
	if (ftdi_usb_reset(ftdi) < 0 || ftdi_set_latency_timer(ftdi, 2) < 0 ||
	    ftdi_tcioflush(ftdi) < 0)
		die("USB-Blaster setup failed");
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	atexit(release_fpga);

	put(idle);
	flush();
	uint8_t id = silicon_id();
	fprintf(stderr, "EPCS silicon ID 0x%02x%s\n", id, id == 0x12 ? " (EPCS4)" : "");
	if (id != 0x12) {
		fprintf(stderr, "ocb-epcs: expected an EPCS4 (0x12); check the cable and power\n");
		return 1;
	}

	if (!strcmp(argv[1], "id") && argc == 2) {
		/* done */
	} else if (!strcmp(argv[1], "read") && argc == 3) {
		read_epcs(0, image, EPCS_SIZE);
		FILE *f = fopen(argv[2], "wb");
		if (!f || fwrite(image, 1, EPCS_SIZE, f) != EPCS_SIZE || fclose(f)) {
			fprintf(stderr, "ocb-epcs: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		fprintf(stderr, "read 512 KB into %s\n", argv[2]);
	} else if (!strcmp(argv[1], "write") && argc == 4) {
		uint32_t offset = (uint32_t)strtoul(argv[3], NULL, 0);
		memset(image, 0xff, sizeof image);
		size_t n = load(argv[2], image, EPCS_SIZE - offset);
		write_epcs(offset, image, (n + SECTOR - 1) / SECTOR * SECTOR);
	} else if (!strcmp(argv[1], "program") && argc == 4) {
		memset(image, 0xff, sizeof image);
		size_t n = load(argv[2], image, EPCS_SIZE);
		static const uint8_t header[] = {0xff, 0x6a, 0xd6, 0xff, 0x7f};
		if (n < 32 || memcmp(image + 15, header, sizeof header)) {
			fprintf(stderr, "ocb-epcs: %s isn't a Cyclone .rpd file\n", argv[2]);
			return 1;
		}
		for (size_t i = 0; i < n; i++)
			image[i] = reverse(image[i]);
		for (size_t i = FLASH_OFFSET; i < n; i++)
			if (image[i] != 0xff) {
				fprintf(stderr, "ocb-epcs: the bitstream reaches into 0x%05x\n", FLASH_OFFSET);
				return 1;
			}
		if (load(argv[3], image + FLASH_OFFSET, EPCS_SIZE - FLASH_OFFSET) != EPCS_SIZE - FLASH_OFFSET) {
			fprintf(stderr, "ocb-epcs: %s isn't a 64 KB WikiReader flash image\n", argv[3]);
			return 1;
		}
		write_epcs(0, image, EPCS_SIZE);
	} else {
		usage();
	}

	flush();
	return 0;
}
