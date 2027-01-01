/*
 * keyboard - driver for the keyboard port of an FPGA board
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "standard.h"

#include <regs.h>
#include <samo.h>

#include "event.h"
#include "interrupt.h"
#include "vector.h"
#include "keyboard.h"


void Keyboard_interrupt(void) __attribute__((interrupt_handler));

static bool present;
static bool started;  // the controller has answered

// The characters of the usage IDs KEYCODE_A to KEYCODE_SLASH and of the
// keypad from KEYCODE_KEYPAD_SLASH to KEYCODE_KEYPAD_PERIOD.
static const char plain[] =
	"abcdefghijklmnopqrstuvwxyz1234567890\r\033\b\t -=[]\\#;'`,./";
static const char shifted[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\r\033\b\t _+{}|~:\"~<>?";
static const char keypad[] = "/*-+\r1234567890.";

static uint8_t modifiers;  // KEYMOD_*, of the keys held down
static uint8_t held;       // the eight modifier keys, bit n for 0xe0 + n
static bool caps_lock, caps_held;

static void key(uint8_t code, bool down)
{
	if (code >= KEYCODE_LEFT_CTRL) {
		uint8_t bit = 1 << (code - KEYCODE_LEFT_CTRL);
		held = down ? held | bit : held & ~bit;
		modifiers = (0 != (held & 0x11) ? KEYMOD_CTRL : 0) |
			(0 != (held & 0x22) ? KEYMOD_SHIFT : 0) |
			(0 != (held & 0x44) ? KEYMOD_ALT : 0);
	} else if (KEYCODE_CAPS_LOCK == code) {
		if (down && !caps_held) {
			caps_lock = !caps_lock;
		}
		caps_held = down;
	}

	event_t e;
	e.item_type = down ? EVENT_KEY_DOWN : EVENT_KEY_UP;
	e.key.code = code;
	e.key.modifiers = modifiers;
	Event_put(&e);
	if (!down) {
		return;
	}

	char c = 0;
	if (code >= KEYCODE_A && code <= KEYCODE_SLASH) {
		bool upper = 0 != (modifiers & KEYMOD_SHIFT);
		if (code < KEYCODE_1 && caps_lock) {
			upper = !upper;
		}
		c = (upper ? shifted : plain)[code - KEYCODE_A];
		if (0 != (modifiers & KEYMOD_CTRL) && c >= '@' && c <= 'z') {
			c &= 0x1f;
		}
	} else if (code >= KEYCODE_KEYPAD_SLASH && code <= KEYCODE_KEYPAD_PERIOD) {
		c = keypad[code - KEYCODE_KEYPAD_SLASH];
	}
	if (0 != c) {
		e.item_type = EVENT_KEY;
		e.key.code = c;
		Event_put(&e);
	}
}


void Keyboard_initialise(void)
{
	static bool initialised = false;
	if (!initialised) {
		initialised = true;
		if (!board_has_keyboard()) {
			return;
		}
		Event_initialise();

		Interrupt_type state = Interrupt_disable();

		REG_INT_PP01L = (REG_INT_PP01L & 0xf0) | 0x06;  // P0 priority

		// The controller answers with its version and then sends the
		// keys pressed from now on.
		REG_KEYBOARD_CONTROL = 0;
		for (unsigned int i = 0; i < 100000; i++) {
			if (0 != (REG_KEYBOARD_CONTROL & KEYBOARD_TX_FREE)) {
				break;
			}
		}
		REG_KEYBOARD_MESSAGE = KEYBOARD_MESSAGE(KEYBOARD_HELLO, 0, 0);

		Vector_set(VECTOR_Port_input_interrupt_0, Keyboard_interrupt);
		REG_INT_FK01_FP03 = FP0;   // clear the flag
		REG_INT_EK01_EP03 |= EP0;  // enable the request of the port
		REG_KEYBOARD_CONTROL = KEYBOARD_RX_ENABLE;
		present = true;

		Interrupt_enable(state);
	}
}


bool Keyboard_present(void)
{
	return present;
}


void Keyboard_interrupt(void)
{
	Interrupt_SaveR15();  // must be first

	// The flag is set when a message arrives, so it is cleared before the
	// messages are read until none waits.
	REG_INT_FK01_FP03 = FP0;
	for (;;) {
		uint32_t word = REG_KEYBOARD_MESSAGE;  // the read removes it
		if (0 == (word & KEYBOARD_VALID)) {
			break;
		}
		if (KEYBOARD_VERSION == KEYBOARD_TYPE(word)) {
			started = true;
		} else if (started && KEYBOARD_KEY == KEYBOARD_TYPE(word)) {
			key(word & 0xff, 0 != (word >> 8 & 0xff));
		}
	}

	Interrupt_RestoreR15();  // must be last
}
