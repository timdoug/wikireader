#include <stdint.h>

#define UART_DIRECTION_TXRX 3
#define UART_DATA_BITS_5 0
#define UART_DATA_BITS_6 1
#define UART_DATA_BITS_7 2
#define UART_DATA_BITS_8 3
#define UART_STOP_BITS_1 1
#define UART_STOP_BITS_2 3
#define UART_PARITY_NONE 0
#define UART_PARITY_ODD 1
#define UART_PARITY_EVEN 2
#define UART_LSB_FIRST 0
struct bflb_uart_config_s {
    uint32_t baudrate; uint8_t direction, data_bits, stop_bits, parity, bit_order,
    flow_ctrl, tx_fifo_threshold, rx_fifo_threshold;
};
void bflb_uart_init(struct bflb_device_s *dev, const struct bflb_uart_config_s *cfg);
void bflb_uart_disable(struct bflb_device_s *dev);
int bflb_uart_putchar(struct bflb_device_s *dev, int ch);
int bflb_uart_getchar(struct bflb_device_s *dev);
bool bflb_uart_txready(struct bflb_device_s *dev);
