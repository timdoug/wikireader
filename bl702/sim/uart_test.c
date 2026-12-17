/*
 * Host test of src/uart_bridge.c: the CDC-ACM side is driven the way the
 * macOS ACM driver and serial_run.py drive it (SET_LINE_CODING 57600 8N1,
 * DTR, data both ways), and the UART side is a byte model of the FPGA
 * console at a fixed 57600 baud.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "stubs/usbd_core.h"
#include "stubs/bflb_gpio.h"
#include "stubs_uart/FreeRTOS.h"
#include "stubs_uart/task.h"
#include "stubs_uart/usbd_cdc_acm.h"
#include "stubs_uart/bflb_uart.h"
#include "uart_bridge.h"
#include "usb_eps.h"

void usbd_cdc_acm_set_line_coding(uint8_t, uint8_t, struct cdc_line_coding *);
void usbd_cdc_acm_get_line_coding(uint8_t, uint8_t, struct cdc_line_coding *);
void usbd_cdc_acm_set_dtr(uint8_t, uint8_t, bool);

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- UART model: the FPGA console runs at 57600 8N1 only ---- */
static struct bflb_device_s uart1, gpio;
static struct bflb_uart_config_s uart_cfg;
static int uart_inits;
static char wire_to_fpga[8192]; static int to_fpga_len;
static const char *fpga_tx; static int fpga_tx_pos;
static bool uart_matches_fpga(void)
{
    return uart_cfg.baudrate == 57600 && uart_cfg.data_bits == UART_DATA_BITS_8 &&
           uart_cfg.stop_bits == UART_STOP_BITS_1 && uart_cfg.parity == UART_PARITY_NONE;
}
void bflb_uart_init(struct bflb_device_s *d, const struct bflb_uart_config_s *c) { (void)d; uart_cfg = *c; uart_inits++; }
void bflb_uart_disable(struct bflb_device_s *d) { (void)d; }
#define TX_FIFO 32
static int tx_fifo;              /* bytes waiting in the BL702 TX FIFO */
static int blocking_puts;        /* putchar calls that would wait on hardware */
bool bflb_uart_txready(struct bflb_device_s *d) { (void)d; return tx_fifo < TX_FIFO; }
int bflb_uart_putchar(struct bflb_device_s *d, int ch)
{
    (void)d;
    if (tx_fifo >= TX_FIFO) blocking_puts++; else tx_fifo++;
    /* A byte sent at another speed arrives as something else, or not at all */
    wire_to_fpga[to_fpga_len++] = uart_matches_fpga() ? (char)ch : '?';
    return 0;
}
int bflb_uart_getchar(struct bflb_device_s *d)
{
    (void)d;
    if (!fpga_tx || !fpga_tx[fpga_tx_pos]) return -1;
    char c = fpga_tx[fpga_tx_pos++];
    return uart_matches_fpga() ? c : '?';
}
struct bflb_device_s *bflb_device_get_by_name(const char *n) { return strcmp(n, "uart1") ? &gpio : &uart1; }
void bflb_gpio_uart_init(struct bflb_device_s *dev, uint8_t pin, uint8_t func) { (void)dev; (void)pin; (void)func; }

/* ---- FreeRTOS: run the task loop a bounded number of times ---- */
static jmp_buf task_exit; static int delays_left;
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (TaskHandle_t)1; }
static double line_credit;
static void tick_1ms(void)
{
    line_credit += 57600.0 / 10 / 1000;
    while (line_credit >= 1 && tx_fifo > 0) { tx_fifo--; line_credit -= 1; }
    if (tx_fifo == 0 && line_credit > 1) line_credit = 1;
}
void vTaskDelay(TickType_t t) { (void)t; tick_1ms(); if (--delays_left <= 0) longjmp(task_exit, 1); }
TickType_t xTaskGetTickCountFromISR(void) { return 0; }
int eTaskGetState(TaskHandle_t h) { (void)h; return 0; }
static void run_task(int delays) { delays_left = delays; if (!setjmp(task_exit)) uart_task(NULL); }

/* ---- USB device core ---- */
static struct usbd_endpoint *eps[16][2];
static uint8_t *out_buf[16];
static char host_rx[4096]; static int host_rx_len;
static bool in_busy;
struct usbd_interface *usbd_cdc_acm_init_intf(uint8_t b, struct usbd_interface *i) { (void)b; return i; }
void usbd_add_interface(uint8_t b, struct usbd_interface *i) { (void)b; (void)i; }
void usbd_add_endpoint(uint8_t b, struct usbd_endpoint *e) { (void)b; eps[e->ep_addr & 15][!!(e->ep_addr & 0x80)] = e; }
static uint32_t out_armed[16];
int usbd_ep_start_read(uint8_t b, uint8_t ep, uint8_t *d, uint32_t l)
{
    (void)b;
    CHECK(!out_armed[ep & 15], "OUT 0x%02x armed twice", ep);
    out_buf[ep & 15] = d; out_armed[ep & 15] = l;
    return 0;
}
void usbd_ep_out_hold(uint8_t ep) { (void)ep; }
int usbd_ep_out_resume(uint8_t ep, uint8_t *d, uint32_t l) { return usbd_ep_start_read(0, ep, d, l); }
int usbd_ep_start_write(uint8_t b, uint8_t ep, const uint8_t *d, uint32_t l)
{
    (void)b;
    CHECK(!in_busy, "IN write while busy");
    memcpy(host_rx + host_rx_len, d, l); host_rx_len += l;
    in_busy = true;
    /* the host reads it at once: complete the transfer */
    in_busy = false;
    eps[ep & 15][1]->ep_cb(0, ep, l);
    return 0;
}
/* One bulk OUT packet; returns 0 when the device NAKs (endpoint not armed) */
static int host_send_packet(const char *s, int n)
{
    unsigned i = CDC_OUT_EP & 15;
    if (!out_armed[i]) return 0;
    if ((uint32_t)n > out_armed[i]) n = out_armed[i];
    if (n > 64) n = 64;
    memcpy(out_buf[i], s, n);
    out_armed[i] = 0;
    eps[i][0]->ep_cb(0, CDC_OUT_EP, n);
    return n;
}
static void host_write(const char *s)
{
    int n = strlen(s), done = 0;
    while (done < n) {
        int k = host_send_packet(s + done, n - done);
        CHECK(k > 0, "host_write NAKed");
        if (!k) return;
        done += k;
    }
}

int main(void)
{
    uart_bridge_usb_init(0);
    uart_bridge_uart_init();
    uart_bridge_start();
    usbd_cdc_acm_set_dtr(0, 1, true);

    /* serial_run.py: open, set 57600 8N1, read the speed back */
    struct cdc_line_coding lc = { 57600, 0, 0, 8 }, got;
    usbd_cdc_acm_set_line_coding(0, 1, &lc);
    usbd_cdc_acm_get_line_coding(0, 1, &got);
    CHECK(got.dwDTERate == 57600 && got.bDataBits == 8, "GET_LINE_CODING returned %u baud", got.dwDTERate);
    run_task(1);
    CHECK(uart_cfg.baudrate == 57600, "UART at %u baud after SET_LINE_CODING 57600", uart_cfg.baudrate);

    /* FPGA console -> host */
    fpga_tx = "load: kernel.elf\r\nEXEC: 268437504\r\n";
    run_task(3);
    host_rx[host_rx_len] = 0;
    CHECK(!strcmp(host_rx, fpga_tx), "host read \"%s\"", host_rx);

    /* host -> FPGA console */
    host_write("apple\r");
    run_task(5);
    wire_to_fpga[to_fpga_len] = 0;
    CHECK(!strcmp(wire_to_fpga, "apple\r"), "FPGA received \"%s\"", wire_to_fpga);

    /* A 4000-byte paste: the bridge holds the host off with NAKs, never
     * waits on the FIFO, and delivers every byte in order */
    static char paste[4001];
    for (int i = 0; i < 4000; i++) paste[i] = 'a' + i % 26;
    to_fpga_len = 0;
    int sent = 0, ms = 0, naks = 0;
    while (to_fpga_len < 4000 && ms < 5000) {
        if (sent < 4000) {
            int k = host_send_packet(paste + sent, 4000 - sent);
            if (k) sent += k; else naks++;
        }
        run_task(1);
        ms++;
    }
    CHECK(to_fpga_len == 4000 && !memcmp(wire_to_fpga, paste, 4000),
          "FPGA received %d of 4000 bytes", to_fpga_len);
    CHECK(blocking_puts == 0, "%d putchar calls would have waited on a full FIFO", blocking_puts);
    CHECK(naks > 0, "the host was never held off");
    printf("paste: 4000 bytes in %d ms (line rate %.0f ms), %d NAKed packets\n",
           ms, 4000 / 5.76, naks);

    printf("%s (%d failure%s)\n", failures ? "FAIL" : "PASS", failures, failures == 1 ? "" : "s");
    return failures != 0;
}

/* CherryUSB weak default (class/cdc/usbd_cdc_acm.c), used when the bridge
 * does not override it */
__attribute__((weak)) void usbd_cdc_acm_get_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *lc)
{
    (void)busid; (void)intf;
    lc->dwDTERate = 2000000; lc->bDataBits = 8; lc->bParityType = 0; lc->bCharFormat = 0;
}
