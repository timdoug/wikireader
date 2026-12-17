/* Host stand-in for the LHAL GPIO API used by jtag_gpio_init(). */
#ifndef BFLB_GPIO_H
#define BFLB_GPIO_H
#include <stdint.h>
struct bflb_device_s { int unused; };
#define GPIO_PIN_0 0
#define GPIO_PIN_1 1
#define GPIO_PIN_2 2
#define GPIO_PIN_15 15
#define GPIO_INPUT 0x1
#define GPIO_OUTPUT 0x2
#define GPIO_FLOAT 0
#define GPIO_SMT_EN 0
#define GPIO_DRV_3 0
struct bflb_device_s *bflb_device_get_by_name(const char *name);
void bflb_gpio_init(struct bflb_device_s *dev, uint8_t pin, uint32_t cfg);
#endif
#ifndef GPIO_PIN_26
#define GPIO_PIN_26 26
#define GPIO_PIN_27 27
#define GPIO_UART_FUNC_UART1_TX 0x10
#define GPIO_UART_FUNC_UART1_RX 0x11
void bflb_gpio_uart_init(struct bflb_device_s *dev, uint8_t pin, uint8_t func);
#endif
