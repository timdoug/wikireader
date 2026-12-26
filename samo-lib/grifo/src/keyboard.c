/*
 * keyboard - driver for the PS/2 keyboard port of an FPGA board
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

// USB HID usage IDs of the scan code set 2 codes 0x00 to 0x83, and zero
// for a code without a key.
static const uint8_t usage[0x84] = {
	[0x01] = KEYCODE_F9, [0x03] = KEYCODE_F5, [0x04] = KEYCODE_F3,
	[0x05] = KEYCODE_F1, [0x06] = KEYCODE_F2, [0x07] = KEYCODE_F12,
	[0x09] = KEYCODE_F10, [0x0a] = KEYCODE_F8, [0x0b] = KEYCODE_F6,
	[0x0c] = KEYCODE_F4, [0x0d] = KEYCODE_TAB, [0x0e] = KEYCODE_GRAVE,
	[0x11] = KEYCODE_LEFT_ALT, [0x12] = KEYCODE_LEFT_SHIFT,
	[0x14] = KEYCODE_LEFT_CTRL, [0x15] = KEYCODE_A + 'q' - 'a',
	[0x16] = KEYCODE_1,
	[0x1a] = KEYCODE_A + 'z' - 'a', [0x1b] = KEYCODE_A + 's' - 'a',
	[0x1c] = KEYCODE_A, [0x1d] = KEYCODE_A + 'w' - 'a',
	[0x1e] = KEYCODE_1 + 1,
	[0x21] = KEYCODE_A + 'c' - 'a', [0x22] = KEYCODE_A + 'x' - 'a',
	[0x23] = KEYCODE_A + 'd' - 'a', [0x24] = KEYCODE_A + 'e' - 'a',
	[0x25] = KEYCODE_1 + 3, [0x26] = KEYCODE_1 + 2,
	[0x29] = KEYCODE_SPACE, [0x2a] = KEYCODE_A + 'v' - 'a',
	[0x2b] = KEYCODE_A + 'f' - 'a', [0x2c] = KEYCODE_A + 't' - 'a',
	[0x2d] = KEYCODE_A + 'r' - 'a', [0x2e] = KEYCODE_1 + 4,
	[0x31] = KEYCODE_A + 'n' - 'a', [0x32] = KEYCODE_A + 'b' - 'a',
	[0x33] = KEYCODE_A + 'h' - 'a', [0x34] = KEYCODE_A + 'g' - 'a',
	[0x35] = KEYCODE_A + 'y' - 'a', [0x36] = KEYCODE_1 + 5,
	[0x3a] = KEYCODE_A + 'm' - 'a', [0x3b] = KEYCODE_A + 'j' - 'a',
	[0x3c] = KEYCODE_A + 'u' - 'a', [0x3d] = KEYCODE_1 + 6,
	[0x3e] = KEYCODE_1 + 7,
	[0x41] = KEYCODE_COMMA, [0x42] = KEYCODE_A + 'k' - 'a',
	[0x43] = KEYCODE_A + 'i' - 'a', [0x44] = KEYCODE_A + 'o' - 'a',
	[0x45] = KEYCODE_0, [0x46] = KEYCODE_1 + 8,
	[0x49] = KEYCODE_PERIOD, [0x4a] = KEYCODE_SLASH,
	[0x4b] = KEYCODE_A + 'l' - 'a', [0x4c] = KEYCODE_SEMICOLON,
	[0x4d] = KEYCODE_A + 'p' - 'a', [0x4e] = KEYCODE_MINUS,
	[0x52] = KEYCODE_APOSTROPHE, [0x54] = KEYCODE_LEFT_BRACKET,
	[0x55] = KEYCODE_EQUALS,
	[0x58] = KEYCODE_CAPS_LOCK, [0x59] = KEYCODE_RIGHT_SHIFT,
	[0x5a] = KEYCODE_ENTER, [0x5b] = KEYCODE_RIGHT_BRACKET,
	[0x5d] = KEYCODE_BACKSLASH,
	[0x61] = KEYCODE_NON_US_BACKSLASH,
	[0x66] = KEYCODE_BACKSPACE,
	[0x69] = KEYCODE_KEYPAD_1, [0x6b] = KEYCODE_KEYPAD_1 + 3,
	[0x6c] = KEYCODE_KEYPAD_1 + 6,
	[0x70] = KEYCODE_KEYPAD_0, [0x71] = KEYCODE_KEYPAD_PERIOD,
	[0x72] = KEYCODE_KEYPAD_1 + 1, [0x73] = KEYCODE_KEYPAD_1 + 4,
	[0x74] = KEYCODE_KEYPAD_1 + 5, [0x75] = KEYCODE_KEYPAD_1 + 7,
	[0x76] = KEYCODE_ESCAPE, [0x77] = KEYCODE_NUM_LOCK,
	[0x78] = KEYCODE_F11, [0x79] = KEYCODE_KEYPAD_PLUS,
	[0x7a] = KEYCODE_KEYPAD_1 + 2, [0x7b] = KEYCODE_KEYPAD_MINUS,
	[0x7c] = KEYCODE_KEYPAD_ASTERISK, [0x7d] = KEYCODE_KEYPAD_1 + 8,
	[0x7e] = KEYCODE_SCROLL_LOCK,
	[0x83] = KEYCODE_F7,
};

// The usage ID of a code that followed the 0xe0 prefix.
static uint8_t extended_usage(uint8_t code)
{
	switch (code) {
	case 0x11: return KEYCODE_RIGHT_ALT;
	case 0x14: return KEYCODE_RIGHT_CTRL;
	case 0x1f: return KEYCODE_LEFT_GUI;
	case 0x27: return KEYCODE_RIGHT_GUI;
	case 0x2f: return KEYCODE_MENU;
	case 0x4a: return KEYCODE_KEYPAD_SLASH;
	case 0x5a: return KEYCODE_KEYPAD_ENTER;
	case 0x69: return KEYCODE_END;
	case 0x6b: return KEYCODE_LEFT;
	case 0x6c: return KEYCODE_HOME;
	case 0x70: return KEYCODE_INSERT;
	case 0x71: return KEYCODE_DELETE;
	case 0x72: return KEYCODE_DOWN;
	case 0x74: return KEYCODE_RIGHT;
	case 0x75: return KEYCODE_UP;
	case 0x7a: return KEYCODE_PAGE_DOWN;
	case 0x7d: return KEYCODE_PAGE_UP;
	}
	return 0;  // the shifts sent around Print Screen and the grey keys
}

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


static bool extended, released;

static void scan_code(uint8_t code)
{
	if (0xe0 == code) {
		extended = true;
	} else if (0xf0 == code) {
		released = true;
	} else {
		uint8_t id = extended ? extended_usage(code) :
			code < SizeOfArray(usage) ? usage[code] : 0;
		if (0 != id) {
			key(id, !released);
		}
		extended = false;
		released = false;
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

		REG_PS2_CONTROL = 0;
		while (0 != (REG_PS2_DATA & PS2_DATA_VALID)) {
			// discard what was typed before now
		}

		Vector_set(VECTOR_Port_input_interrupt_0, Keyboard_interrupt);
		REG_INT_FK01_FP03 = FP0;   // clear the flag
		REG_INT_EK01_EP03 |= EP0;  // enable the request of the port
		REG_PS2_CONTROL = PS2_CONTROL_ENABLE;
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

	// The flag is set when a byte enters the empty queue, so it is cleared
	// before the queue is read until it is empty.
	REG_INT_FK01_FP03 = FP0;
	for (;;) {
		uint32_t word = REG_PS2_DATA;  // the read removes the byte
		if (0 == (word & PS2_DATA_VALID)) {
			break;
		}
		scan_code(word & 0xff);
	}

	Interrupt_RestoreR15();  // must be last
}
