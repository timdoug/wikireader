/* ISP command handler for the open BL702 RAM flasher; see isp.h. */
#include <string.h>
#include "isp.h"
#include "sha256.h"

static uint8_t req[4 + 8 + ISP_MAX_DATA];
static uint32_t req_len;
static uint8_t resp[4 + ISP_MAX_DATA];

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static void ok(void)
{
    isp_send((const uint8_t *)"OK", 2);
}

/* resp[4..4+len) holds the data */
static void ok_data(uint32_t len)
{
    resp[0] = 'O'; resp[1] = 'K';
    resp[2] = len; resp[3] = len >> 8;
    isp_send(resp, 4 + len);
}

static void fail(uint16_t err)
{
    uint8_t r[4] = { 'F', 'L', (uint8_t)err, (uint8_t)(err >> 8) };
    isp_send(r, 4);
}

static int in_flash(uint32_t addr, uint32_t len)
{
    uint32_t size = isp_flash_size();
    return addr <= size && len <= size - addr;
}

static void execute(uint8_t cmd, const uint8_t *p, uint32_t n)
{
    switch (cmd) {
    case 0x10: {                                         /* get_boot_info */
        memset(resp + 4, 0, 24);
        put32(resp + 4, 0xffffffffu);                    /* "a loader, not the ROM" */
        put32(resp + 4 + 8, isp_flash_size());           /* bytes 4..7: sign, encrypt = 0 */
        put32(resp + 4 + 12, isp_flash_jedec_id());
        isp_chip_id(resp + 4 + 16);
        ok_data(24);
        return;
    }
    case 0x21:                                           /* reset */
        ok();
        isp_reset();
        return;
    case 0x30: {                                         /* flash_erase */
        if (n != 8) { fail(ISP_ERR_LENGTH); return; }
        uint32_t start = get32(p), end = get32(p + 4);
        if (end < start || !in_flash(start, end - start)) { fail(ISP_ERR_RANGE); return; }
        uint32_t first = start & ~(ISP_SECTOR - 1);
        uint32_t last = (end + ISP_SECTOR - 1) & ~(ISP_SECTOR - 1);
        if (last > first && isp_flash_erase(first, last - first) != 0) { fail(ISP_ERR_FLASH); return; }
        ok();
        return;
    }
    case 0x31: {                                         /* flash_write */
        if (n < 4 || n - 4 > ISP_MAX_DATA) { fail(ISP_ERR_LENGTH); return; }
        uint32_t addr = get32(p);
        if (!in_flash(addr, n - 4)) { fail(ISP_ERR_RANGE); return; }
        if (isp_flash_write(addr, p + 4, n - 4) != 0) { fail(ISP_ERR_FLASH); return; }
        ok();
        return;
    }
    case 0x32: {                                         /* flash_read */
        if (n != 8) { fail(ISP_ERR_LENGTH); return; }
        uint32_t addr = get32(p), len = get32(p + 4);
        if (len > ISP_MAX_DATA) { fail(ISP_ERR_LENGTH); return; }
        if (!in_flash(addr, len)) { fail(ISP_ERR_RANGE); return; }
        if (isp_flash_read(addr, resp + 4, len) != 0) { fail(ISP_ERR_FLASH); return; }
        ok_data(len);
        return;
    }
    case 0x36:                                           /* flash_read_jedec */
        put32(resp + 4, isp_flash_jedec_id());
        ok_data(4);
        return;
    case 0x3d: {                                         /* flash_sha256 */
        if (n != 8) { fail(ISP_ERR_LENGTH); return; }
        uint32_t addr = get32(p), len = get32(p + 4);
        if (!in_flash(addr, len)) { fail(ISP_ERR_RANGE); return; }
        struct sha256 s;
        sha256_init(&s);
        while (len) {
            uint32_t k = len < ISP_MAX_DATA ? len : ISP_MAX_DATA;
            if (isp_flash_read(addr, resp + 4, k) != 0) { fail(ISP_ERR_FLASH); return; }
            sha256_update(&s, resp + 4, k);
            addr += k; len -= k;
        }
        sha256_final(&s, resp + 4);
        ok_data(32);
        return;
    }
    default: {
        int k = (cmd & 0xf0) == 0x70 ? isp_platform_command(cmd, p, n, resp + 4, ISP_MAX_DATA) : -1;
        if (k < 0) { fail(ISP_ERR_COMMAND); return; }
        ok_data((uint32_t)k);
        return;
    }
    }
}

__attribute__((weak)) int isp_platform_command(uint8_t cmd, const uint8_t *payload, uint32_t len,
                                               uint8_t *out, uint32_t max)
{
    (void)cmd; (void)payload; (void)len; (void)out; (void)max;
    return -1;
}

void isp_receive(const uint8_t *data, uint32_t len)
{
    while (len) {
        /* Handshake bytes ('U') between requests are answered once with OK */
        if (req_len == 0 && *data == 'U') {
            while (len && *data == 'U') { data++; len--; }
            ok();
            continue;
        }
        uint32_t want = 4;
        if (req_len >= 4)
            want = 4 + (req[2] | (uint32_t)req[3] << 8);
        if (want > sizeof(req)) {                        /* can't hold it: drop */
            req_len = 0;
            fail(ISP_ERR_LENGTH);
            return;
        }
        uint32_t take = want - req_len < len ? want - req_len : len;
        memcpy(req + req_len, data, take);
        req_len += take; data += take; len -= take;
        if (req_len < 4) continue;
        uint32_t n = req[2] | (uint32_t)req[3] << 8;
        if (req_len < 4 + n) continue;

        uint8_t sum = req[2] + req[3];
        for (uint32_t i = 0; i < n; i++) sum += req[4 + i];
        req_len = 0;
        if (n && sum != req[1]) { fail(ISP_ERR_CHECKSUM); continue; }
        execute(req[0], req + 4, n);
    }
}
