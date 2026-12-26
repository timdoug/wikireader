#ifndef KEYBOARD_H
#define KEYBOARD_H

#include "standard.h"

/* The PS/2 keyboard port of an FPGA board (samo_a1.h): scan code set 2
 * bytes become EVENT_KEY_DOWN and EVENT_KEY_UP with a USB HID usage ID,
 * and a press that types a character is followed by an EVENT_KEY with
 * that character. A board without the port is left alone. */
void Keyboard_initialise(void);

//*[present]: true on a board with a hardware keyboard, which sends
//*[present]: EVENT_KEY_DOWN, EVENT_KEY_UP and EVENT_KEY for typed characters
//*[present]: requires a kernel providing syscall 48
bool Keyboard_present(void);

#endif /* KEYBOARD_H */
