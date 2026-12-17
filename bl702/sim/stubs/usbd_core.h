/* Host stand-in for the CherryUSB device core: only what the firmware uses. */
#ifndef USBD_CORE_H
#define USBD_CORE_H
#include <stdint.h>
#include <stdbool.h>
#define USB_NOCACHE_RAM_SECTION
#define USB_MEM_ALIGNX __attribute__((aligned(4)))
typedef void (*usbd_endpoint_callback)(uint8_t busid, uint8_t ep, uint32_t nbytes);
struct usbd_endpoint { uint8_t ep_addr; usbd_endpoint_callback ep_cb; };
struct usbd_interface { uint8_t intf_num; };
void usbd_add_interface(uint8_t busid, struct usbd_interface *intf);
void usbd_add_endpoint(uint8_t busid, struct usbd_endpoint *ep);
int usbd_ep_start_write(uint8_t busid, uint8_t ep, const uint8_t *data, uint32_t len);
int usbd_ep_start_read(uint8_t busid, uint8_t ep, uint8_t *data, uint32_t len);
#endif
