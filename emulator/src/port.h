#ifndef PORT_H
#define PORT_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "mem.h"
#include "c33.h"
#include "itc.h"

/* I/O port block, REG_BASE+0x380..0x3d5. */
/* Port A data, which the boot code reads for the board revision; the SDRAM
   configuration follows from it (samo_a1.h: revision 8 or 6 is a 16 MB
   board, anything else 32 MB). WREMU_BOARD_REV sets it. */
#define PORTA_BASE 0x0c00u
#define PORTA_LEN  0x0004u

#define PORT_BASE 0x0380u
#define PORT_LEN  0x0056u    /* through SMPK1 at 0x3d5 */

#define OFF_P5D   (0x38au - PORT_BASE)
#define OFF_P3D   (0x386u - PORT_BASE)

/* Chip selects on this board (samo-lib/include/samo.h, boards/samo_a1.h).
   Both active low, both on port 5. */
#define CS_SDCARD_BIT 0
#define CS_EEPROM_BIT 2

/* Port 6 bits 0..2 are the three front buttons, read by the boot menu. */
#define OFF_P6D   (0x38cu - PORT_BASE)
#define BUTTON_MASK 0x07

/*
 * Key-input interrupt comparator. The three buttons are P60..P62
 * (REG_KINTSEL_SPPK01 = 0x04 in grifo's Button_initialise); the controller
 * raises KINT0 when the selected port bits stop matching SCPK0, and the
 * handler re-arms by writing the new state back.
 */
#define OFF_P0D   (0x380u - PORT_BASE)
#define OFF_IOC6  (0x38du - PORT_BASE)
#define OFF_IOC0  (0x381u - PORT_BASE)

/*
 * The power switch is P03, with its own port interrupt rather than the key
 * comparator the three front buttons share.
 */
#define POWER_BIT 3
#define VECTOR_PORT_INPUT_3 19

/*
 * Shutdown is signalled on P63. power_off() in boards/samo_a1.h drives it
 * as an output and toggles it forever; circuitry outside the chip watches
 * for that and cuts the rails. Nothing in software ever returns from it.
 */
#define POWEROFF_BIT 3

/*
 * Port 5's function register for pins 0..3.  Two bits per pin, and P53's
 * pair selects SDA10 -- an SDRAM address line.  boards/samo_a1.h turns it
 * on in init_ram() with the comment "enable SDA10 on P53", and anything
 * that writes this register as a whole byte to configure P50 takes the
 * SDRAM's addressing with it.
 */
#define OFF_P5CFP03 (0x3aau - PORT_BASE)
#define P53_FUNC_MASK 0xc0u
#define P53_FUNC_SDA10 0x80u

#define OFF_SCPK0 (0x3d2u - PORT_BASE)
#define OFF_SMPK0 (0x3d4u - PORT_BASE)
#define OFF_KSEL  (0x3d0u - PORT_BASE)
#define OFF_PSEL  (0x3c0u - PORT_BASE)
#define OFF_PPOL  (0x3c2u - PORT_BASE)
#define OFF_PEL   (0x3c3u - PORT_BASE)
#define VECTOR_KEY_INPUT_0 20

struct port {
	uint8_t reg[PORT_LEN];
	unsigned long writes;
	const struct itc *itc;
	unsigned long button_events;
	bool     power_off_requested;
	unsigned power_off_toggles;

	/* For the pins this port holds that other devices depend on. */
	struct c33 *cpu;
	struct eeprom *eeprom;
	uint32_t sdram_size;
};

void port_attach(struct mem *m, struct port *p, const struct itc *itc);

/*
 * The port to the keyboard controller of the OneChipBook-12
 * (rtl/boards/onechipbook12/keyboard.sv), mapped when WREMU_BOARD_REV is 14,
 * with a model of the controller (keyboard-mcu/README.md there describes the
 * messages). A message word is at REG_BASE+0x1e00 and a control word after it,
 * with the request on port input 0. WREMU_USB_SERIAL names a file or terminal
 * for the serial port that the controller passes on.
 */
#define KEYBOARD_BASE 0x1e00u
#define KEYBOARD_LEN  0x0008u
#define KEYBOARD_QUEUE 64
struct keyboard {
	uint32_t queue[KEYBOARD_QUEUE];
	unsigned head, count;
	uint32_t enable;	/* bit 0 receive, bit 1 send */
	bool requested, serial_on;
	uint8_t switches;
	int serial;		/* file descriptor, -1 without one */
	struct itc *itc;
};
/* True when the board has the keyboard port. */
bool keyboard_attach(struct mem *m, struct keyboard *k, struct itc *itc);
/* Bytes from the serial port, if the guest uses it. */
void keyboard_poll(struct keyboard *k);
/*
 * Press or release the key named at text: a character, or one of {up}
 * {down} {left} {right} {enter} {esc} {tab} {bksp} {pgup} {pgdn} {home}
 * {end} {f5}. An upper-case letter is typed with Shift held. Returns the
 * length of the name in text, or 0 for a key outside the table.
 */
size_t keyboard_key(struct keyboard *k, const char *text, bool down);
/* Watch for the SDRAM losing the pin that addresses it.  Optional: without
   it the function registers are just bits that read back. */
void port_watch_sdram(struct port *p, struct c33 *cpu);
/* End the FLASH's command when its chip select rises, as the part does,
   rather than at the next SPI character: drivers release and reassert it
   between commands without clocking anything in between. */
struct eeprom;
void port_watch_eeprom(struct port *p, struct eeprom *e);
void port_reset(struct port *p);   /* keeps the controller link */
/* Press or release one of the three front buttons: 0 random, 1 search,
   2 history. Raises the key-input interrupt if the controller wants it. */
void port_button(struct port *p, struct c33 *cpu, unsigned n, bool pressed);
/* The power switch, which is a separate pin and a separate interrupt. */
void port_power_button(struct port *p, struct c33 *cpu, bool pressed);
/* True while the given port-5 chip select is asserted (driven low). */
bool port_cs_low(const struct port *p, unsigned bit);
/* P32 is the active-low SD supply enable. P33 controls the bus buffer,
   so the card can draw power even before the buffer is enabled. */
bool port_sd_powered(const struct port *p);
/* P33, active high, enables the level buffer between the S1C33 and the
   card: every bus line runs through it, so with it off the card sees no
   clock and no chip select and the host reads an idle bus. */
bool port_sd_buffered(const struct port *p);

#endif /* PORT_H */
