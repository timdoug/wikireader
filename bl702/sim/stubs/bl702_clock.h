/* Host stand-in for the BL702 clock query used by jtag_set_frequency(). */
#ifndef BL702_CLOCK_H
#define BL702_CLOCK_H
#include <stdint.h>
typedef enum { BL_SYSTEM_CLOCK_ROOT, BL_SYSTEM_CLOCK_FCLK } BL_System_Clock_Type;
uint32_t Clock_System_Clock_Get(BL_System_Clock_Type type);
#endif
