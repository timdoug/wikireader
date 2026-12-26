/*
 * event queue
 *
 * Copyright (c) 2009 Openmoko Inc.
 *
 * Authors   Christopher Hall <hsw@openmoko.com>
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

#if !defined(_EVENT_H_)
#define _EVENT_H_ 1

#include "standard.h"

//+MakeSystemCalls: types
typedef enum {
	EVENT_NONE = 0,
	EVENT_KEY,
	EVENT_TOUCH_DOWN,
	EVENT_TOUCH_MOTION,
	EVENT_TOUCH_UP,
	EVENT_BUTTON_DOWN,
	EVENT_BUTTON_UP,
	EVENT_BATTERY_LOW,
	EVENT_KEY_DOWN,
	EVENT_KEY_UP,
} event_item_t;

// The key of EVENT_KEY_DOWN and EVENT_KEY_UP: a USB HID keyboard usage ID.
// Letters run from KEYCODE_A to KEYCODE_Z, digits from KEYCODE_1 to
// KEYCODE_0, function keys from KEYCODE_F1 to KEYCODE_F12 and keypad
// digits from KEYCODE_KEYPAD_1 to KEYCODE_KEYPAD_0.
typedef enum {
	KEYCODE_A = 0x04,
	KEYCODE_Z = 0x1d,
	KEYCODE_1 = 0x1e,
	KEYCODE_0 = 0x27,
	KEYCODE_ENTER = 0x28,
	KEYCODE_ESCAPE = 0x29,
	KEYCODE_BACKSPACE = 0x2a,
	KEYCODE_TAB = 0x2b,
	KEYCODE_SPACE = 0x2c,
	KEYCODE_MINUS = 0x2d,
	KEYCODE_EQUALS = 0x2e,
	KEYCODE_LEFT_BRACKET = 0x2f,
	KEYCODE_RIGHT_BRACKET = 0x30,
	KEYCODE_BACKSLASH = 0x31,
	KEYCODE_SEMICOLON = 0x33,
	KEYCODE_APOSTROPHE = 0x34,
	KEYCODE_GRAVE = 0x35,
	KEYCODE_COMMA = 0x36,
	KEYCODE_PERIOD = 0x37,
	KEYCODE_SLASH = 0x38,
	KEYCODE_CAPS_LOCK = 0x39,
	KEYCODE_F1 = 0x3a,
	KEYCODE_F2, KEYCODE_F3, KEYCODE_F4, KEYCODE_F5, KEYCODE_F6, KEYCODE_F7,
	KEYCODE_F8, KEYCODE_F9, KEYCODE_F10, KEYCODE_F11, KEYCODE_F12,
	KEYCODE_PRINT_SCREEN = 0x46,
	KEYCODE_SCROLL_LOCK = 0x47,
	KEYCODE_PAUSE = 0x48,
	KEYCODE_INSERT = 0x49,
	KEYCODE_HOME = 0x4a,
	KEYCODE_PAGE_UP = 0x4b,
	KEYCODE_DELETE = 0x4c,
	KEYCODE_END = 0x4d,
	KEYCODE_PAGE_DOWN = 0x4e,
	KEYCODE_RIGHT = 0x4f,
	KEYCODE_LEFT = 0x50,
	KEYCODE_DOWN = 0x51,
	KEYCODE_UP = 0x52,
	KEYCODE_NUM_LOCK = 0x53,
	KEYCODE_KEYPAD_SLASH = 0x54,
	KEYCODE_KEYPAD_ASTERISK = 0x55,
	KEYCODE_KEYPAD_MINUS = 0x56,
	KEYCODE_KEYPAD_PLUS = 0x57,
	KEYCODE_KEYPAD_ENTER = 0x58,
	KEYCODE_KEYPAD_1 = 0x59,
	KEYCODE_KEYPAD_0 = 0x62,
	KEYCODE_KEYPAD_PERIOD = 0x63,
	KEYCODE_NON_US_BACKSLASH = 0x64,
	KEYCODE_MENU = 0x65,
	KEYCODE_LEFT_CTRL = 0xe0,
	KEYCODE_LEFT_SHIFT = 0xe1,
	KEYCODE_LEFT_ALT = 0xe2,
	KEYCODE_LEFT_GUI = 0xe3,
	KEYCODE_RIGHT_CTRL = 0xe4,
	KEYCODE_RIGHT_SHIFT = 0xe5,
	KEYCODE_RIGHT_ALT = 0xe6,
	KEYCODE_RIGHT_GUI = 0xe7,
} keycode_t;

// The modifier keys held down at an EVENT_KEY_DOWN or EVENT_KEY_UP.
enum {
	KEYMOD_SHIFT = 1 << 0,
	KEYMOD_CTRL = 1 << 1,
	KEYMOD_ALT = 1 << 2,
};

typedef enum {
	BUTTON_RANDOM,
	BUTTON_SEARCH,
	BUTTON_HISTORY,
	BUTTON_POWER,
} button_t;

typedef struct event_struct {
	event_item_t item_type;
	unsigned long time_stamp;
	union {
		// EVENT_KEY: code is a typed character, from the serial
		// console or a hardware keyboard.
		// EVENT_KEY_DOWN, EVENT_KEY_UP: code is a keycode_t and
		// modifiers the KEYMOD_* bits; a held key repeats
		// EVENT_KEY_DOWN.
		struct {
			uint8_t code;
			uint8_t modifiers;
		} key;

		struct {
			button_t code;
		} button;

		struct {
			int x, y;
		} touch;

		struct {
			uint32_t millivolts;
		} battery;
	};
} event_t;
//-MakeSystemCalls: types


void Event_initialise();

// clear the whole queue
void Event_flush(void);

// copy to buffer
// return false if buffer is already full
bool Event_put(const event_t *event);

// copy from buffer
//*[get]: get the next event if available otherwise return EVENT_NONE
event_item_t Event_get(event_t *event);

// copy from buffer
//*[peek]: peek the next event if available otherwise return EVENT_NONE
//*[peek]: the event queue pointer does not change after the call
event_item_t Event_peek(event_t *event);

//*[wait]: never returns EVENT_NONE
//*[wait]: instead runs callback ater a 2 minute timeout
//*[wait]: callback returns true to wait another timeout period
//*[wait]: or false to shutdown and power off the system
// This is a user code callback (via Suspend) - do not use in the kernel
event_item_t Event_wait(event_t *event, Standard_BoolCallBackType *callback, void *arg);

//*[wait_timeout]: wait for input or a short timeout, returning EVENT_NONE on timeout
//*[wait_timeout]: microseconds is capped at 1000000; zero only checks the queue
//*[wait_timeout]: CPU HALT only: timer_get, UART clocks and SD supply are unchanged
//*[wait_timeout]: requires a kernel providing syscall 47
event_item_t Event_wait_timeout(event_t *event, unsigned long microseconds);

#endif
