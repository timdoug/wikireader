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
 * port registers exist only there (rtl/boards/onechipbook12/keyboard.sv). A
 * read of the message word removes a message of the keyboard controller, and
 * bit 0 of the control word enables the request on port input 0. The flag
 * of that interrupt is set when a message arrives, so the handler clears the
 * flag and then reads until no message waits.
 *
 * A key message has a USB HID usage and the state of the key. /dev/kbd0
 * reports the characters of a US layout and the special keys of the keyboard
 * codec.
 */

#define WR_PORT_A          (S1C33_REGBASE + 0x0c01)
#define WR_REVISION_OCB12  14
#define WR_KEY_MESSAGE     (S1C33_REGBASE + 0x1e00)
#define WR_KEY_CONTROL     (S1C33_REGBASE + 0x1e04)
#define WR_KEY_VALID       (1u << 31)
#define WR_KEY_TYPE(w)     (((w) >> 16) & 0x3f)
#define WR_KEY_KEY         1
#define WR_KEY_VERSION     2
#define WR_KEY_HELLO       (1 << 16)
#define WR_KEY_ENABLE      1
#define WR_KEY_TXFREE      (1 << 9)
#define WR_KEY_QUEUE       32

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct wr_key_s
{
  char plain;
  char shifted;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* The usages 0x04 to 0x38 */

static const struct wr_key_s g_keys[] =
{
  {'a', 'A'},  {'b', 'B'},  {'c', 'C'},  {'d', 'D'},  {'e', 'E'},
  {'f', 'F'},  {'g', 'G'},  {'h', 'H'},  {'i', 'I'},  {'j', 'J'},
  {'k', 'K'},  {'l', 'L'},  {'m', 'M'},  {'n', 'N'},  {'o', 'O'},
  {'p', 'P'},  {'q', 'Q'},  {'r', 'R'},  {'s', 'S'},  {'t', 'T'},
  {'u', 'U'},  {'v', 'V'},  {'w', 'W'},  {'x', 'X'},  {'y', 'Y'},
  {'z', 'Z'},  {'1', '!'},  {'2', '@'},  {'3', '#'},  {'4', '$'},
  {'5', '%'},  {'6', '^'},  {'7', '&'},  {'8', '*'},  {'9', '('},
  {'0', ')'},  {'\n', '\n'}, {0x1b, 0x1b}, {'\b', '\b'}, {'\t', '\t'},
  {' ', ' '},  {'-', '_'},  {'=', '+'},  {'[', '{'},  {']', '}'},
  {'\\', '|'}, {0, 0},      {';', ':'},  {'\'', '"'}, {'`', '~'},
  {',', '<'},  {'.', '>'},  {'/', '?'}
};

static struct keyboard_lowerhalf_s g_keyboard;
static sem_t g_messages = SEM_INITIALIZER(0);
static uint16_t g_queue[WR_KEY_QUEUE];
static uint8_t g_head;
static uint8_t g_tail;
static bool g_started;
static bool g_shift[2];
static bool g_control[2];
static bool g_capslock;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static uint32_t wr_keyboard_special(uint8_t code)
{
  switch (code)
    {
      case 0x52:
        return KEYCODE_UP;

      case 0x51:
        return KEYCODE_DOWN;

      case 0x50:
        return KEYCODE_LEFT;

      case 0x4f:
        return KEYCODE_RIGHT;

      case 0x4a:
        return KEYCODE_HOME;

      case 0x4d:
        return KEYCODE_END;

      case 0x4b:
        return KEYCODE_PAGEUP;

      case 0x4e:
        return KEYCODE_PAGEDOWN;

      case 0x49:
        return KEYCODE_INSERT;

      case 0x4c:
        return KEYCODE_FWDDEL;

      default:
        return KEYCODE_NORMAL;
    }
}

/* A key: the usage in bits 7:0, and above them 0 for a release, 1 for a
 * press and 2 for a repeat.
 */

static void wr_keyboard_key(uint16_t key)
{
  uint8_t code = key & 0xff;
  bool released = (key >> 8) == 0;
  uint32_t special;
  bool shift;
  char ch;

  if (code == 0xe1 || code == 0xe5)
    {
      g_shift[code == 0xe5] = !released;
      return;
    }

  if (code == 0xe0 || code == 0xe4)
    {
      g_control[code == 0xe4] = !released;
      return;
    }

  if (code == 0x39)
    {
      if (!released)
        {
          g_capslock = !g_capslock;
        }

      return;
    }

  special = wr_keyboard_special(code);
  if (special != KEYCODE_NORMAL)
    {
      keyboard_event(&g_keyboard, special,
                     released ? KEYBOARD_SPECREL : KEYBOARD_SPECPRESS);
      return;
    }

  if (code < 4 || code >= 4 + sizeof(g_keys) / sizeof(g_keys[0]) ||
      g_keys[code - 4].plain == 0)
    {
      return;
    }

  shift = g_shift[0] || g_shift[1];
  ch = g_keys[code - 4].plain;
  if (g_capslock && ch >= 'a' && ch <= 'z')
    {
      shift = !shift;
    }

  if (shift)
    {
      ch = g_keys[code - 4].shifted;
    }

  if ((g_control[0] || g_control[1]) &&
      (ch == ' ' || (ch >= '@' && ch <= '_') || (ch >= 'a' && ch <= 'z')))
    {
      ch &= 0x1f;
    }

  keyboard_event(&g_keyboard, (uint8_t)ch,
                 released ? KEYBOARD_RELEASE : KEYBOARD_PRESS);
}

static int wr_keyboard_interrupt(int irq, void *context, void *arg)
{
  uint32_t word;
  uint8_t next;

  putreg8(1, S1C33_INT_FP03);
  for (; ; )
    {
      word = getreg32(WR_KEY_MESSAGE);
      if ((word & WR_KEY_VALID) == 0)
        {
          break;
        }

      /* The keys from before the answer to the start are old */

      if (WR_KEY_TYPE(word) == WR_KEY_VERSION)
        {
          g_started = true;
        }

      if (!g_started || WR_KEY_TYPE(word) != WR_KEY_KEY)
        {
          continue;
        }

      next = (g_head + 1) % WR_KEY_QUEUE;
      if (next != g_tail)
        {
          g_queue[g_head] = word;
          g_head = next;
          nxsem_post(&g_messages);
        }
    }

  return OK;
}

/* A mutex is locked in keyboard_event(), so the keys are decoded in a
 * thread.
 */

static int wr_keyboard_thread(int argc, char **argv)
{
  irqstate_t flags;
  uint16_t key;

  for (; ; )
    {
      if (nxsem_wait_uninterruptible(&g_messages) < 0)
        {
          continue;
        }

      flags = up_irq_save();
      key = g_queue[g_tail];
      g_tail = (g_tail + 1) % WR_KEY_QUEUE;
      up_irq_restore(flags);
      wr_keyboard_key(key);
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
 *   Register /dev/kbd0 on a board with the keyboard port.
 *
 * Returned Value:
 *   OK with the keyboard registered, -ENODEV on a board without the port,
 *   or another negated errno.
 *
 ****************************************************************************/

int wikireader_keyboard_initialize(void)
{
  int ret;
  int i;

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

  /* The controller answers the start with a version and then sends the keys
   * pressed from now on.
   */

  putreg32(0, WR_KEY_CONTROL);
  for (i = 0; i < 100000; i++)
    {
      if ((getreg32(WR_KEY_CONTROL) & WR_KEY_TXFREE) != 0)
        {
          break;
        }
    }

  putreg32(WR_KEY_HELLO, WR_KEY_MESSAGE);

  putreg8(1, S1C33_INT_FP03);
  modifyreg8(S1C33_INT_PP01, 7, 6);
  up_enable_irq(C33_IRQ_PORT0);
  putreg32(WR_KEY_ENABLE, WR_KEY_CONTROL);
  return OK;
}
