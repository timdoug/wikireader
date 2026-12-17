/*
 * Open BL702 RAM flasher for the Tang Primer 20K Dock.
 *
 * Loaded into RAM by the mask ROM (702-BOOT held at power-on), it enumerates
 * as a CDC-ACM device and serves the ISP commands in isp.h, so the flash can
 * be read, erased, written and hashed without the closed Bouffalo
 * eflash_loader. Everything here runs from RAM, so the flash can be
 * rewritten in place.
 */
#include <string.h>
#include "board.h"
#include "bl702_glb.h"
#include "bflb_flash.h"
#include "bflb_efuse.h"
#include "bflb_sf_cfg.h"
#include "bl702_sf_cfg_ext.h"
#include "bflb_irq.h"
#include "usbd_core.h"
#include "usbd_cdc_acm.h"
#include "isp.h"

#define CDC_INT_EP  0x83
#define CDC_OUT_EP  0x04
#define CDC_IN_EP   0x85
#define PACKET      64

void usb_descriptors_init(uint8_t busid);

static USB_MEM_ALIGNX uint8_t out_packet[PACKET];
static uint8_t rx_ring[8192];
static volatile uint32_t rx_head, rx_tail;        /* head: ISR, tail: main loop */
static volatile bool out_held, in_busy, configured;

static uint32_t rx_free(void) { return sizeof(rx_ring) - (rx_head - rx_tail); }

static void out_cb(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid; (void)ep;
    uint32_t h = rx_head;
    for (uint32_t i = 0; i < nbytes; i++) rx_ring[(h + i) % sizeof(rx_ring)] = out_packet[i];
    rx_head = h + nbytes;
    if (rx_free() >= PACKET) usbd_ep_start_read(0, CDC_OUT_EP, out_packet, PACKET);
    else out_held = true;
}

static void in_cb(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid; (void)ep; (void)nbytes;
    in_busy = false;
}

static struct usbd_endpoint out_ep = { .ep_addr = CDC_OUT_EP, .ep_cb = out_cb };
static struct usbd_endpoint in_ep = { .ep_addr = CDC_IN_EP, .ep_cb = in_cb };
static struct usbd_interface intf0, intf1;

static void usb_event(uint8_t busid, uint8_t event)
{
    (void)busid;
    if (event == USBD_EVENT_CONFIGURED) {
        configured = true;
        usbd_ep_start_read(0, CDC_OUT_EP, out_packet, PACKET);
    } else if (event == USBD_EVENT_RESET) {
        configured = false;
        in_busy = false;
    }
}

void usbd_cdc_acm_set_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *lc)
{
    (void)busid; (void)intf; (void)lc;     /* USB only; the rate has no effect */
}

/* ---- isp.h hooks ---- */
void isp_send(const uint8_t *data, uint32_t len)
{
    while (in_busy && configured) {}
    in_busy = true;
    usbd_ep_start_write(0, CDC_IN_EP, data, len);
    while (in_busy && configured) {}
    if (len % PACKET == 0) {               /* end the transfer for the host */
        in_busy = true;
        usbd_ep_start_write(0, CDC_IN_EP, NULL, 0);
        while (in_busy && configured) {}
    }
}

/* JEDEC ID of the flash, 0 until stage 6 looks it up in the SDK flash
 * table successfully. With 0 the size is 0 and every flash command fails the range check in
 * isp.c. */
static uint32_t jedec_id;

/*
 * After a boot to RAM the flash state is whatever the ROM left, and
 * bflb_flash_init() in board_init() returns early with the static default
 * config, so the flash is set up here in stages. flash_setup() runs them at
 * boot; command 0x71 runs one stage at a time after USB is up, so a stage
 * that hangs shows up as a missing reply. The stages follow
 * bflb_sf_cfg_flash_identify() with the controller owned by the system bus,
 * the pads chosen by the eFuse device info (internal 512 KB on SF2 on the
 * Dock), and single line I/O without continuous read: the quad enable bit
 * is left as it is, so the status register is never written.
 */
static bflb_efuse_device_info_type dev_info;

static spi_flash_cfg_type *flash_cfg(void)
{
    uint8_t *cfg;
    uint32_t len;
    bflb_flash_get_cfg(&cfg, &len);
    return (spi_flash_cfg_type *)cfg;
}

static uint8_t flash_pin_cfg(void)
{
    return (dev_info.flash_info << 2) | dev_info.sf_swap_cfg;
}

/* Returns the reply length, or -1 for a bad stage. Stage 2 takes the
 * controller timing: clk_delay, clk_invert, rx_clk_invert. */
static int flash_stage(uint8_t stage, const uint8_t *arg, uint32_t nargs, uint8_t *out)
{
    switch (stage) {
    case 1:                                 /* eFuse device info */
        bflb_efuse_get_device_info(&dev_info);
        out[0] = dev_info.flash_info;
        out[1] = dev_info.sf_swap_cfg;
        out[2] = dev_info.psram_info;
        out[3] = dev_info.package;
        return 4;
    case 2: {                               /* controller on, system bus owner */
        if (nargs != 3)
            return -1;
        struct sf_ctrl_cfg_type ctrl = {
            .owner = SF_CTRL_OWNER_SAHB,
            .clk_delay = arg[0],
            .clk_invert = arg[1],
            .rx_clk_invert = arg[2],
        };
        bflb_sf_ctrl_enable(&ctrl);
        return 0;
    }
    case 3:                                 /* pads */
        if (dev_info.flash_info > BFLB_FLASH_CFG_SF1_EXT_17_22)
            return -1;
        bflb_sf_cfg_init_flash_gpio(flash_pin_cfg(), 0);
        return 0;
    case 4:                                 /* wake, leave continuous read */
        bflb_sflash_release_powerdown(flash_cfg());
        bflb_sflash_reset_continue_read(flash_cfg());
        bflb_sflash_disable_burst_wrap(flash_cfg());
        return 0;
    case 5: {                               /* JEDEC ID */
        uint32_t id = 0;
        bflb_sflash_get_jedecid(flash_cfg(), (uint8_t *)&id);
        memcpy(out, &id, 4);
        return 4;
    }
    case 6: {                               /* config from the SDK table */
        uint32_t id = 0;
        int ret;
        bflb_sflash_get_jedecid(flash_cfg(), (uint8_t *)&id);
        id &= 0xffffff;
        ret = bflb_sf_cfg_get_flash_cfg_need_lock_ext(id, flash_cfg(), 0, 0);
        if (ret == 0) {
            flash_cfg()->io_mode = SF_CTRL_NIO_MODE;
            flash_cfg()->c_read_support = 0;
            jedec_id = id;
        }
        memcpy(out, &id, 4);
        out[4] = ret == 0;
        return 5;
    }
    default:
        return -1;
    }
}

/*
 * Controller timing measured on the Dock with command 0x71: clock delay 0,
 * clock and receive clock inverted, the values the ROM leaves in SF_CTRL_0.
 * Each extra step of clock delay shifts the read data by one bit.
 */
static void flash_setup(void)
{
    static const uint8_t timing[3] = { 0, 1, 1 };
    uint8_t out[8];

    flash_stage(1, NULL, 0, out);
    flash_stage(2, timing, sizeof(timing), out);
    if (flash_stage(3, NULL, 0, out) < 0)
        return;
    flash_stage(4, NULL, 0, out);
    flash_stage(6, NULL, 0, out);
}

/*
 * 0x70 peek   addr(4) words(4) -> the words, read 32 bits at a time
 * 0x71 flash  stage(1) args    -> see flash_stage()
 */
int isp_platform_command(uint8_t cmd, const uint8_t *p, uint32_t n, uint8_t *out, uint32_t max)
{
    if (cmd == 0x70 && n == 8) {
        uint32_t addr, words;
        memcpy(&addr, p, 4);
        memcpy(&words, p + 4, 4);
        if (addr % 4 || words == 0 || words * 4 > max)
            return -1;
        for (uint32_t i = 0; i < words; i++) {
            uint32_t v = *(volatile uint32_t *)(addr + 4 * i);
            memcpy(out + 4 * i, &v, 4);
        }
        return (int)(words * 4);
    }
    if (cmd == 0x71 && n >= 1)
        return flash_stage(p[0], p + 1, n - 1, out);
    return -1;
}

int isp_flash_erase(uint32_t addr, uint32_t len) { return bflb_flash_erase(addr, len); }
int isp_flash_write(uint32_t addr, const uint8_t *d, uint32_t len) { return bflb_flash_write(addr, (uint8_t *)d, len); }
int isp_flash_read(uint32_t addr, uint8_t *d, uint32_t len) { return bflb_flash_read(addr, d, len); }
/* JEDEC capacity byte n: 2^n bytes */
uint32_t isp_flash_size(void) { return jedec_id ? 1u << ((jedec_id >> 16) & 0x1f) : 0; }
uint32_t isp_flash_jedec_id(void) { return jedec_id; }
void isp_chip_id(uint8_t id[8]) { bflb_efuse_get_chipid(id); }

/*
 * The ROM starts this program with a CPU reset only, so the USB transceiver
 * still has the D+ pull-up of the ROM loader on and the host still lists
 * the ROM device: without a detach it is not enumerated again, and the
 * new descriptors stay unread. Turning the transceiver and the pull-up off
 * for 100 ms gives the host a detach; usb_dc_init() turns both on again.
 */
static void usb_detach(void)
{
    uint32_t v = BL_RD_REG(GLB_BASE, GLB_USB_XCVR);
    v = BL_CLR_REG_BIT(v, GLB_USB_ENUM);
    v = BL_CLR_REG_BIT(v, GLB_PU_USB);
    BL_WR_REG(GLB_BASE, GLB_USB_XCVR, v);
    bflb_mtimer_delay_ms(100);
}

/* The system reset also leaves the transceiver on; without a detach the
 * host lists the flasher descriptors in place of the firmware that boots
 * next. */
void isp_reset(void)
{
    bflb_mtimer_delay_ms(20);
    usb_detach();
    GLB_SW_System_Reset();
}

int main(void)
{
    GLB_Select_Internal_Flash();           /* the Dock flash is on the SF2 pads */
    board_init();

    usb_detach();
    flash_setup();
    usb_descriptors_init(0);
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &intf0));
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &intf1));
    usbd_add_endpoint(0, &out_ep);
    usbd_add_endpoint(0, &in_ep);
    usbd_initialize(0, 0x4000D800, usb_event);

    for (;;) {
        uint32_t t = rx_tail, h = rx_head;
        while (t != h) {
            uint32_t idx = t % sizeof(rx_ring);
            uint32_t n = h - t;
            if (n > sizeof(rx_ring) - idx) n = sizeof(rx_ring) - idx;
            isp_receive(&rx_ring[idx], n);
            t += n;
        }
        rx_tail = t;
        if (out_held && rx_free() >= PACKET) {
            out_held = false;
            usbd_ep_start_read(0, CDC_OUT_EP, out_packet, PACKET);
        }
    }
}
