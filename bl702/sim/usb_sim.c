/*
 * Host-side USB for the firmware: the CherryUSB calls used by dirtyjtag.c,
 * and interposed libusb calls from openFPGALoader. A bulk OUT transfer is
 * split into 64-byte packets for the firmware endpoint callback, which
 * queues them. dirtyjtag_poll() stands in for the firmware task and runs
 * the queued commands against the TAP model: when the endpoint is unarmed
 * (every slot full, the host would get NAKs), before each bulk IN transfer,
 * and at close. A bulk IN transfer returns up to its length from the bytes
 * the firmware queued with usbd_ep_start_write(), or times out when the
 * queue is empty.
 *
 * Loaded into openFPGALoader with DYLD_INSERT_LIBRARIES.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "stubs/usbd_core.h"
#include "stubs/bflb_gpio.h"
#include "sim.h"

/* ---- firmware entry points (src/dirtyjtag.c, src/jtag_gpio.c) ---- */
void dirtyjtag_init(uint8_t busid);
void dirtyjtag_start(void);
void dirtyjtag_poll(void);
void jtag_gpio_init(void);

/* ---- CherryUSB stand-ins ---- */
static struct usbd_endpoint *eps[16][2];       /* [num][dir_in] */
static uint8_t *out_buf[16];
static uint32_t out_len[16];
static uint8_t in_data[16][4096];      /* IN bytes not yet read by the host */
static uint32_t in_len[16];

void usbd_add_interface(uint8_t busid, struct usbd_interface *intf) { (void)busid; (void)intf; }

void usbd_add_endpoint(uint8_t busid, struct usbd_endpoint *ep)
{
    (void)busid;
    eps[ep->ep_addr & 0x0f][!!(ep->ep_addr & 0x80)] = ep;
}

int usbd_ep_start_read(uint8_t busid, uint8_t ep, uint8_t *data, uint32_t len)
{
    (void)busid;
    out_buf[ep & 0x0f] = data;
    out_len[ep & 0x0f] = len;
    return 0;
}

/* bflb_usb_v1.c flow control. On silicon a packet NAKed by an unarmed OUT
 * endpoint still sets DONE, and the driver then completes the transfer
 * again with the previous length; sim_bulk() models that unless the DONE
 * interrupt of the endpoint is masked with usbd_ep_out_hold(). */
static bool done_masked[16];
static uint32_t last_len[16];
static uint64_t n_stale;
void usbd_ep_out_hold(uint8_t ep) { done_masked[ep & 0x0f] = true; }
int usbd_ep_out_resume(uint8_t ep, uint8_t *data, uint32_t len)
{
    done_masked[ep & 0x0f] = false;
    return usbd_ep_start_read(0, ep, data, len);
}

/* The host controller takes the IN packets at once: the transfer completes
 * here and the bytes stay queued until libusb_bulk_transfer() reads them */
int usbd_ep_start_write(uint8_t busid, uint8_t ep, const uint8_t *data, uint32_t len)
{
    (void)busid;
    unsigned n = ep & 0x0f;
    if (in_len[n] + len > sizeof(in_data[n])) { fprintf(stderr, "sim: IN queue overflow\n"); abort(); }
    memcpy(in_data[n] + in_len[n], data, len);
    in_len[n] += len;
    struct usbd_endpoint *e = eps[n][1];
    if (e) e->ep_cb(0, ep, len);
    return 0;
}

/* jtag_gpio_init() and the CMD_INFO handler call these */
#include "bl702_clock.h"
uint32_t Clock_System_Clock_Get(BL_System_Clock_Type type) { (void)type; return 144000000; }
struct bflb_device_s *bflb_device_get_by_name(const char *name) { (void)name; static struct bflb_device_s d; return &d; }
void bflb_gpio_init(struct bflb_device_s *dev, uint8_t pin, uint32_t cfg) { (void)dev; (void)pin; (void)cfg; }

#include "uart_bridge.h"
void uart_bridge_get_debug(struct uart_debug_state *s) { memset(s, 0, sizeof(*s)); }
void uart_bridge_get_task_debug(uint32_t out[5]) { memset(out, 0, 5 * sizeof(uint32_t)); }

/* The task is never created here, so these are never called */
#include "FreeRTOS.h"
#include "task.h"
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return NULL; }
void vTaskNotifyGiveFromISR(TaskHandle_t h, BaseType_t *woken) { (void)h; (void)woken; }
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) { (void)clear; (void)wait; return 0; }

/* ---- libusb interposition ---- */
typedef struct libusb_context libusb_context;
typedef struct libusb_device_handle libusb_device_handle;
int libusb_init(libusb_context **ctx);
void libusb_exit(libusb_context *ctx);
libusb_device_handle *libusb_open_device_with_vid_pid(libusb_context *ctx, uint16_t vid, uint16_t pid);
int libusb_claim_interface(libusb_device_handle *h, int intf);
int libusb_release_interface(libusb_device_handle *h, int intf);
void libusb_close(libusb_device_handle *h);
int libusb_bulk_transfer(libusb_device_handle *h, unsigned char ep, unsigned char *data,
                         int length, int *transferred, unsigned int timeout);

#define LIBUSB_ERROR_TIMEOUT (-7)
#define LIBUSB_ERROR_OVERFLOW (-8)
#define LIBUSB_ERROR_PIPE (-9)

static uint64_t n_out, n_out_pkts, n_in, n_in_timeout, out_bytes, in_bytes;
static char fake_handle;

static int sim_init(libusb_context **ctx) { if (ctx) *ctx = NULL; return 0; }
static void sim_exit(libusb_context *ctx)
{
    (void)ctx;
    dirtyjtag_poll();
    sim_report("exit");
    fprintf(stderr, "sim: USB: %llu OUT transfers (%llu packets, %llu bytes), %llu IN transfers (%llu bytes), %llu IN timeouts, %llu stale OUT completions\n",
            (unsigned long long)n_out, (unsigned long long)n_out_pkts, (unsigned long long)out_bytes,
            (unsigned long long)n_in, (unsigned long long)in_bytes,
            (unsigned long long)n_in_timeout, (unsigned long long)n_stale);
}

static libusb_device_handle *sim_open(libusb_context *ctx, uint16_t vid, uint16_t pid)
{
    (void)ctx;
    if (vid != 0x1209 || pid != 0xc0ca) return NULL;
    /* Power-on: firmware main() for the parts this harness covers */
    jtag_gpio_init();
    dirtyjtag_init(0);
    dirtyjtag_start();                 /* USBD_EVENT_CONFIGURED */
    return (libusb_device_handle *)&fake_handle;
}

static int sim_claim(libusb_device_handle *h, int intf) { (void)h; return intf == 0 ? 0 : -5; }
static int sim_release(libusb_device_handle *h, int intf) { (void)h; (void)intf; return 0; }
static void sim_close(libusb_device_handle *h) { (void)h; dirtyjtag_poll(); }

static int sim_bulk(libusb_device_handle *h, unsigned char ep, unsigned char *data,
                    int length, int *transferred, unsigned int timeout)
{
    (void)h; (void)timeout;
    unsigned n = ep & 0x0f;
    *transferred = 0;
    if (!(ep & 0x80)) {
        struct usbd_endpoint *e = eps[n][0];
        if (!e) return LIBUSB_ERROR_PIPE;
        int done = 0;
        do {                           /* split into 64-byte packets */
            int pkt = length - done > 64 ? 64 : length - done;
            if (!out_buf[n] && !done_masked[n]) {
                n_stale++;             /* NAK with DONE: stale completion */
                e->ep_cb(0, ep, last_len[n]);
            }
            if (!out_buf[n])           /* NAK until the task frees a slot */
                dirtyjtag_poll();
            if (!out_buf[n]) return LIBUSB_ERROR_PIPE;
            if ((uint32_t)pkt > out_len[n]) return LIBUSB_ERROR_OVERFLOW;
            uint8_t *dst = out_buf[n];
            memcpy(dst, data + done, pkt);
            out_buf[n] = NULL;
            last_len[n] = pkt;
            e->ep_cb(0, ep, pkt);      /* re-arms through usbd_ep_start_read */
            done += pkt;
            n_out_pkts++;
            out_bytes += pkt;
        } while (done < length);
        n_out++;
        *transferred = done;
        return 0;
    }
    n_in++;
    dirtyjtag_poll();
    if (in_len[n] == 0) { n_in_timeout++; return LIBUSB_ERROR_TIMEOUT; }
    int len = in_len[n] < (uint32_t)length ? (int)in_len[n] : length;
    memcpy(data, in_data[n], len);
    memmove(in_data[n], in_data[n] + len, in_len[n] - len);
    in_len[n] -= len;
    *transferred = len;
    in_bytes += len;
    return 0;
}

#define DYLD_INTERPOSE(r, o) \
    __attribute__((used)) static struct { const void *r_; const void *o_; } \
    interpose_##o __attribute__((section("__DATA,__interpose"))) = \
    { (const void *)(unsigned long)&r, (const void *)(unsigned long)&o };

DYLD_INTERPOSE(sim_init, libusb_init)
DYLD_INTERPOSE(sim_exit, libusb_exit)
DYLD_INTERPOSE(sim_open, libusb_open_device_with_vid_pid)
DYLD_INTERPOSE(sim_claim, libusb_claim_interface)
DYLD_INTERPOSE(sim_release, libusb_release_interface)
DYLD_INTERPOSE(sim_close, libusb_close)
DYLD_INTERPOSE(sim_bulk, libusb_bulk_transfer)

/* Enumeration path of newer openFPGALoader (libusb_ll) */
typedef struct libusb_device libusb_device;
long libusb_get_device_list(libusb_context *ctx, libusb_device ***list);
void libusb_free_device_list(libusb_device **list, int unref);
int libusb_get_device_descriptor(libusb_device *dev, void *desc);
uint8_t libusb_get_bus_number(libusb_device *dev);
uint8_t libusb_get_device_address(libusb_device *dev);
int libusb_open(libusb_device *dev, libusb_device_handle **h);

static char fake_dev;
static libusb_device *dev_list[2] = { (libusb_device *)&fake_dev, NULL };

static long sim_get_list(libusb_context *ctx, libusb_device ***list) { (void)ctx; *list = dev_list; return 1; }
static void sim_free_list(libusb_device **list, int unref) { (void)list; (void)unref; }
static uint8_t sim_bus(libusb_device *d) { (void)d; return 1; }
static uint8_t sim_addr(libusb_device *d) { (void)d; return 2; }
static int sim_desc(libusb_device *d, void *out)
{
    (void)d;
    static const uint8_t desc[18] = { 18, 1, 0x00, 0x02, 0xef, 0x02, 0x01, 64,
                                      0x09, 0x12, 0xca, 0xc0, 0x00, 0x01, 1, 2, 3, 1 };
    memcpy(out, desc, sizeof(desc));
    return 0;
}
static int sim_open_dev(libusb_device *d, libusb_device_handle **h)
{
    (void)d;
    *h = sim_open(NULL, 0x1209, 0xc0ca);
    return *h ? 0 : -4;
}
DYLD_INTERPOSE(sim_get_list, libusb_get_device_list)
DYLD_INTERPOSE(sim_free_list, libusb_free_device_list)
DYLD_INTERPOSE(sim_bus, libusb_get_bus_number)
DYLD_INTERPOSE(sim_addr, libusb_get_device_address)
DYLD_INTERPOSE(sim_desc, libusb_get_device_descriptor)
DYLD_INTERPOSE(sim_open_dev, libusb_open)
