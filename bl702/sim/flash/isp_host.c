/*
 * The open flasher command handler (bl702/flasher/src/isp.c) on the host,
 * serving a pseudo-terminal, with a NOR flash model in a file: erase sets
 * 0xff, a write can only clear bits, and a write that needs a 0 -> 1 change
 * fails the command (the tool skipped an erase).
 *
 *   isp_host FLASH_FILE LINK_PATH     prints nothing; LINK_PATH -> pty slave
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <util.h>
#include "isp.h"

static uint8_t *flash;
static uint32_t flash_size;
static int master = -1;
static const char *link_path;
static unsigned long erases, writes, reads;

int isp_flash_erase(uint32_t addr, uint32_t len)
{
    if (addr % ISP_SECTOR || len % ISP_SECTOR || addr + len > flash_size) {
        fprintf(stderr, "isp_host: unaligned erase 0x%x+0x%x\n", addr, len);
        return -1;
    }
    memset(flash + addr, 0xff, len);
    erases++;
    return 0;
}

int isp_flash_write(uint32_t addr, const uint8_t *d, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        if ((flash[addr + i] & d[i]) != d[i]) {
            fprintf(stderr, "isp_host: write to unerased byte at 0x%x\n", addr + i);
            return -1;
        }
        flash[addr + i] &= d[i];
    }
    writes++;
    return 0;
}

int isp_flash_read(uint32_t addr, uint8_t *d, uint32_t len) { memcpy(d, flash + addr, len); reads++; return 0; }
uint32_t isp_flash_size(void) { return flash_size; }
uint32_t isp_flash_jedec_id(void) { return 0x1340c8; }   /* model value */
void isp_chip_id(uint8_t id[8]) { memcpy(id, "\x02\x11\x22\x33\x44\x55\x00\x00", 8); }

void isp_send(const uint8_t *data, uint32_t len)
{
    while (len) {
        ssize_t n = write(master, data, len);
        if (n < 0) { if (errno == EAGAIN) continue; perror("write"); exit(1); }
        data += n; len -= n;
    }
}

void isp_reset(void)
{
    fprintf(stderr, "isp_host: reset after %lu erases, %lu writes, %lu reads\n", erases, writes, reads);
    msync(flash, flash_size, MS_SYNC);
    unlink(link_path);
    exit(0);
}

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: isp_host FLASH LINK\n"); return 2; }
    int fd = open(argv[1], O_RDWR);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0) { perror(argv[1]); return 1; }
    flash_size = st.st_size;
    flash = mmap(NULL, flash_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    int slave;
    char name[128];
    if (openpty(&master, &slave, name, NULL, NULL) < 0) { perror("openpty"); return 1; }
    link_path = argv[2];
    unlink(link_path);
    if (symlink(name, link_path) < 0) { perror("symlink"); return 1; }
    uint8_t buf[512];
    for (;;) {
        ssize_t n = read(master, buf, sizeof(buf));
        if (n > 0) isp_receive(buf, n);
        else if (n < 0 && errno != EAGAIN && errno != EIO) { perror("read"); return 1; }
        else if (n <= 0) usleep(1000);
    }
}
