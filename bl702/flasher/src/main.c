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

int isp_flash_erase(uint32_t addr, uint32_t len) { return bflb_flash_erase(addr, len); }
int isp_flash_write(uint32_t addr, const uint8_t *d, uint32_t len) { return bflb_flash_write(addr, (uint8_t *)d, len); }
int isp_flash_read(uint32_t addr, uint8_t *d, uint32_t len) { return bflb_flash_read(addr, d, len); }
uint32_t isp_flash_size(void) { return bflb_flash_get_size(); }
uint32_t isp_flash_jedec_id(void) { return bflb_flash_get_jedec_id(); }
void isp_chip_id(uint8_t id[8]) { bflb_efuse_get_chipid(id); }
void isp_reset(void)
{
    bflb_mtimer_delay_ms(20);
    GLB_SW_System_Reset();
}

int main(void)
{
    GLB_Select_Internal_Flash();           /* the Dock flash is on the SF2 pads */
    board_init();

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
