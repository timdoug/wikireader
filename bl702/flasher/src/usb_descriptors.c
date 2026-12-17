/* CDC-ACM descriptors for the open BL702 RAM flasher. */
#include "usbd_core.h"
#include "usbd_cdc_acm.h"
#include "bflb_efuse.h"

/* pid.codes test PID; replace with an allocated one before release */
#define USBD_VID       0x1209
#define USBD_PID       0x0001
#define USBD_MAX_POWER 100
#define CONFIG_SIZE    (9 + CDC_ACM_DESCRIPTOR_LEN)

static const uint8_t device_descriptor[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_0, 0xEF, 0x02, 0x01, USBD_VID, USBD_PID, 0x0100, 0x01),
};
static const uint8_t config_descriptor[] = {
    USB_CONFIG_DESCRIPTOR_INIT(CONFIG_SIZE, 0x02, 0x01, USB_CONFIG_BUS_POWERED, USBD_MAX_POWER),
    CDC_ACM_DESCRIPTOR_INIT(0x00, 0x83, 0x04, 0x85, 0x0040, 0x00),
};
static char serial[13];
static const char *strings[] = {
    (const char[]){ 0x09, 0x04 }, "open", "BL702 flasher", serial,
};

static const uint8_t *dev_cb(uint8_t speed) { (void)speed; return device_descriptor; }
static const uint8_t *cfg_cb(uint8_t speed) { (void)speed; return config_descriptor; }
static const char *str_cb(uint8_t speed, uint8_t index)
{
    (void)speed;
    return index < sizeof(strings) / sizeof(strings[0]) ? strings[index] : NULL;
}

static const struct usb_descriptor descriptor = {
    .device_descriptor_callback = dev_cb,
    .config_descriptor_callback = cfg_cb,
    .string_descriptor_callback = str_cb,
};

void usb_descriptors_init(uint8_t busid)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t id[8];
    bflb_efuse_get_chipid(id);
    for (int i = 0; i < 6; i++) {
        serial[2 * i] = hex[id[i] >> 4];
        serial[2 * i + 1] = hex[id[i] & 15];
    }
    usbd_desc_register(busid, &descriptor);
}
