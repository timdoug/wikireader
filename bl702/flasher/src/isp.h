/*
 * ISP command handler for the open BL702 RAM flasher.
 *
 * Framing and command numbers follow the Bouffalo ISP protocol (blisp
 * lib/blisp.c, bflb-mcu-tool libs/bflb_eflash_loader.py):
 *   request   cmd(1) checksum(1) length(2, LE) payload(length)
 *             checksum = low byte of (length bytes + payload bytes)
 *   response  "OK" | "OK" length(2) data | "FL" error(2) | "PD" (pending)
 *
 * Commands
 *   0x10 get_boot_info      -> 24 bytes: ffffffff (a loader, not the ROM),
 *                              4 zero bytes, flash size(4), JEDEC ID(4), chip ID(8)
 *   0x21 reset              -> OK, then the chip resets
 *   0x30 flash_erase        start(4) end(4): sectors touching [start, end)
 *   0x31 flash_write        addr(4) data(n), n <= ISP_MAX_DATA
 *   0x32 flash_read         addr(4) len(4), len <= ISP_MAX_DATA
 *   0x36 flash_read_jedec   -> 4 bytes
 *   0x3d flash_sha256       addr(4) len(4) -> 32 bytes
 *   0x70..0x7f              platform commands (isp_platform_command)
 *
 * The handler is portable C; the platform supplies the hooks below.
 */
#ifndef ISP_H
#define ISP_H
#include <stdint.h>
#include <stddef.h>

#define ISP_MAX_DATA 4096u
#define ISP_SECTOR   4096u

/* Error codes sent after "FL" */
enum {
    ISP_ERR_CHECKSUM = 0x0001,
    ISP_ERR_LENGTH   = 0x0002,
    ISP_ERR_COMMAND  = 0x0003,
    ISP_ERR_RANGE    = 0x0004,
    ISP_ERR_FLASH    = 0x0005,
};

/* Platform hooks */
int isp_flash_erase(uint32_t addr, uint32_t len);       /* whole sectors */
int isp_flash_write(uint32_t addr, const uint8_t *data, uint32_t len);
int isp_flash_read(uint32_t addr, uint8_t *data, uint32_t len);
uint32_t isp_flash_size(void);
uint32_t isp_flash_jedec_id(void);
void isp_chip_id(uint8_t id[8]);
void isp_send(const uint8_t *data, uint32_t len);       /* one response */
void isp_reset(void);                                   /* after OK is sent */

/* Commands 0x70..0x7f for bring-up and diagnostics: the reply data goes to
 * out (at most max bytes). Returns the data length, or -1 for an unknown
 * command. The weak default returns -1 for every command. */
int isp_platform_command(uint8_t cmd, const uint8_t *payload, uint32_t len,
                         uint8_t *out, uint32_t max);

/* Feed received bytes; complete requests are executed as they arrive. */
void isp_receive(const uint8_t *data, uint32_t len);

#endif
