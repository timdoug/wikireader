/****************************************************************************
 * boards/c33/s1c33e07/wikireader/src/wikireader_keyboard.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.  The
 * ASF licenses this file to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance with the
 * License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
 * License for the specific language governing permissions and limitations
 * under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/kthread.h>
#include <nuttx/semaphore.h>
#include <nuttx/input/kbd_codec.h>
#include <nuttx/input/keyboard.h>
#include "s1c33e07.h"
#include "wikireader.h"

/****************************************************************************
 * Preprocessor Definitions
 ****************************************************************************/

/* The laptop keyboard of a OneChipBook-12, an FPGA build of the WikiReader.
 * The revision straps on port A read as revision 14 on that board, and the
 * port registers exist only there. The port is in the register layout of
 * the Altera University Program PS/2 core: a read of the data word removes
 * the oldest scan code byte, and bit 0 of the control word enables the
 * request on port input 0. The flag of that interrupt is set when a byte
 * enters the empty queue, so the handler clears the flag and then reads
 * until the queue is empty.
 *
 * The keyboard sends scan code set 2. /dev/kbd0 reports the characters of
 * a US layout and the special keys of the keyboard codec.
 */

#define WR_PORT_A          (S1C33_REGBASE + 0x0c01)
#define WR_REVISION_OCB12  14
#define WR_PS2_DATA        (S1C33_REGBASE + 0x1e00)
#define WR_PS2_CONTROL     (S1C33_REGBASE + 0x1e04)
#define WR_PS2_VALID       (1 << 15)
#define WR_PS2_ENABLE      1
#define WR_KEY_QUEUE       32

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct wr_scancode_s
{
  uint8_t code;
  char plain;
  char shifted;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct wr_scancode_s g_keys[] =
{
  {0x0e, '`', '~'},  {0x16, '1', '!'},  {0x1e, '2', '@'},  {0x26, '3', '#'},
  {0x25, '4', '$'},  {0x2e, '5', '%'},  {0x36, '6', '^'},  {0x3d, '7', '&'},
  {0x3e, '8', '*'},  {0x46, '9', '('},  {0x45, '0', ')'},  {0x4e, '-', '_'},
  {0x55, '=', '+'},  {0x15, 'q', 'Q'},  {0x1d, 'w', 'W'},  {0x24, 'e', 'E'},
  {0x2d, 'r', 'R'},  {0x2c, 't', 'T'},  {0x35, 'y', 'Y'},  {0x3c, 'u', 'U'},
  {0x43, 'i', 'I'},  {0x44, 'o', 'O'},  {0x4d, 'p', 'P'},  {0x54, '[', '{'},
  {0x5b, ']', '}'},  {0x5d, '\\', '|'}, {0x1c, 'a', 'A'},  {0x1b, 's', 'S'},
  {0x23, 'd', 'D'},  {0x2b, 'f', 'F'},  {0x34, 'g', 'G'},  {0x33, 'h', 'H'},
  {0x3b, 'j', 'J'},  {0x42, 'k', 'K'},  {0x4b, 'l', 'L'},  {0x4c, ';', ':'},
  {0x52, '\'', '"'}, {0x1a, 'z', 'Z'},  {0x22, 'x', 'X'},  {0x21, 'c', 'C'},
  {0x2a, 'v', 'V'},  {0x32, 'b', 'B'},  {0x31, 'n', 'N'},  {0x3a, 'm', 'M'},
  {0x41, ',', '<'},  {0x49, '.', '>'},  {0x4a, '/', '?'},  {0x29, ' ', ' '},
  {0x5a, '\n', '\n'}, {0x66, '\b', '\b'}, {0x0d, '\t', '\t'},
  {0x76, 0x1b, 0x1b}
};

static struct keyboard_lowerhalf_s g_keyboard;
static sem_t g_bytes = SEM_INITIALIZER(0);
static uint8_t g_queue[WR_KEY_QUEUE];
static uint8_t g_head;
static uint8_t g_tail;
static bool g_extended;
static bool g_released;
static bool g_shift[2];
static bool g_control[2];
static bool g_capslock;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/* The special key of an extended scan code, after 0xe0 */

static uint32_t wr_keyboard_special(uint8_t code)
{
  switch (code)
    {
      case 0x75:
        return KEYCODE_UP;

      case 0x72:
        return KEYCODE_DOWN;

      case 0x6b:
        return KEYCODE_LEFT;

      case 0x74:
        return KEYCODE_RIGHT;

      case 0x6c:
        return KEYCODE_HOME;

      case 0x69:
        return KEYCODE_END;

      case 0x7d:
        return KEYCODE_PAGEUP;

      case 0x7a:
        return KEYCODE_PAGEDOWN;

      case 0x70:
        return KEYCODE_INSERT;

      case 0x71:
        return KEYCODE_FWDDEL;

      default:
        return KEYCODE_NORMAL;
    }
}

static void wr_keyboard_key(uint8_t code, bool extended, bool released)
{
  uint32_t special;
  bool shift;
  char ch;
  unsigned int i;

  if (!extended && (code == 0x12 || code == 0x59))
    {
      g_shift[code == 0x59] = !released;
      return;
    }

  if (code == 0x14)
    {
      g_control[extended] = !released;
      return;
    }

  if (!extended && code == 0x58)
    {
      if (!released)
        {
          g_capslock = !g_capslock;
        }

      return;
    }

  if (extended)
    {
      special = wr_keyboard_special(code);
      if (special != KEYCODE_NORMAL)
        {
          keyboard_event(&g_keyboard, special,
                         released ? KEYBOARD_SPECREL : KEYBOARD_SPECPRESS);
          return;
        }

      /* The Enter and the slash of the keypad */

      if (code != 0x5a && code != 0x4a)
        {
          return;
        }
    }

  for (i = 0; i < sizeof(g_keys) / sizeof(g_keys[0]); i++)
    {
      if (g_keys[i].code != code)
        {
          continue;
        }

      shift = g_shift[0] || g_shift[1];
      ch = g_keys[i].plain;
      if (g_capslock && ch >= 'a' && ch <= 'z')
        {
          shift = !shift;
        }

      if (shift)
        {
          ch = g_keys[i].shifted;
        }

      if ((g_control[0] || g_control[1]) &&
          (ch == ' ' || (ch >= '@' && ch <= '_') ||
           (ch >= 'a' && ch <= 'z')))
        {
          ch &= 0x1f;
        }

      keyboard_event(&g_keyboard, (uint8_t)ch,
                     released ? KEYBOARD_RELEASE : KEYBOARD_PRESS);
      return;
    }
}

static void wr_keyboard_byte(uint8_t byte)
{
  if (byte == 0xe0)
    {
      g_extended = true;
    }
  else if (byte == 0xf0)
    {
      g_released = true;
    }
  else
    {
      if (byte < 0x84)
        {
          wr_keyboard_key(byte, g_extended, g_released);
        }

      g_extended = false;
      g_released = false;
    }
}

static int wr_keyboard_interrupt(int irq, void *context, void *arg)
{
  uint32_t word;
  uint8_t next;

  putreg8(1, S1C33_INT_FP03);
  for (; ; )
    {
      word = getreg32(WR_PS2_DATA);
      if ((word & WR_PS2_VALID) == 0)
        {
          break;
        }

      next = (g_head + 1) % WR_KEY_QUEUE;
      if (next != g_tail)
        {
          g_queue[g_head] = word;
          g_head = next;
          nxsem_post(&g_bytes);
        }
    }

  return OK;
}

/* A mutex is locked in keyboard_event(), so the bytes are decoded in a
 * thread.
 */

static int wr_keyboard_thread(int argc, char **argv)
{
  irqstate_t flags;
  uint8_t byte;

  for (; ; )
    {
      if (nxsem_wait_uninterruptible(&g_bytes) < 0)
        {
          continue;
        }

      flags = up_irq_save();
      byte = g_queue[g_tail];
      g_tail = (g_tail + 1) % WR_KEY_QUEUE;
      up_irq_restore(flags);
      wr_keyboard_byte(byte);
    }

  return OK;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: wikireader_keyboard_initialize
 *
 * Description:
 *   Register /dev/kbd0 on a board with the PS/2 keyboard port.
 *
 * Returned Value:
 *   OK with the keyboard registered, -ENODEV on a board without the port,
 *   or another negated errno.
 *
 ****************************************************************************/

int wikireader_keyboard_initialize(void)
{
  int ret;

  if ((8 ^ (getreg8(WR_PORT_A) & 15)) != WR_REVISION_OCB12)
    {
      return -ENODEV;
    }

  ret = keyboard_register(&g_keyboard, "/dev/kbd0", WR_KEY_QUEUE);
  if (ret < 0)
    {
      return ret;
    }

  ret = irq_attach(C33_IRQ_PORT0, wr_keyboard_interrupt, NULL);
  if (ret >= 0)
    {
      ret = kthread_create("wr_keys", 140, 4096, wr_keyboard_thread, NULL);
    }

  if (ret < 0)
    {
      irq_detach(C33_IRQ_PORT0);
      keyboard_unregister(&g_keyboard, "/dev/kbd0");
      return ret;
    }

  /* The scan codes of keys pressed before now are discarded */

  putreg32(0, WR_PS2_CONTROL);
  while ((getreg32(WR_PS2_DATA) & WR_PS2_VALID) != 0)
    {
    }

  putreg8(1, S1C33_INT_FP03);
  modifyreg8(S1C33_INT_PP01, 7, 6);
  up_enable_irq(C33_IRQ_PORT0);
  putreg32(WR_PS2_ENABLE, WR_PS2_CONTROL);
  return OK;
}
