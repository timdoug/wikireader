#include <stdint.h>
struct cdc_line_coding {
    uint32_t dwDTERate; uint8_t bCharFormat; uint8_t bParityType; uint8_t bDataBits;
} __attribute__((packed));
struct usbd_interface *usbd_cdc_acm_init_intf(uint8_t busid, struct usbd_interface *intf);
