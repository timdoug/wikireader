.. SPDX-License-Identifier: GPL-2.0

=================
Booting C33 Linux
=================

The kernel is a flat, physically addressed image linked at
``CONFIG_C33_KERNEL_START``. A bootloader copies the loadable segments of
``vmlinux`` to their addresses and jumps to its entry point, ``_start``, in
supervisor mode with interrupts disabled.

Entry from a bootloader
=======================

=========  ==========================================================
``%r6``    ``0xd00dfeed``, the flattened device tree magic number
``%r7``    physical address of the flattened device tree blob
=========  ==========================================================

The blob must be 8-byte aligned and lie wholly above the end of the kernel
image, including its BSS. The kernel reserves the blob's memory and copies
the tree out of it.

The tree supplies:

- ``/memory``, whose region starts at ``CONFIG_PHYSICAL_START``;
- ``/chosen/bootargs``, the command line, with ``CONFIG_CMDLINE`` used when
  the property is absent;
- ``/reserved-memory`` and ``/memreserve/`` entries, which are honoured.

A blob that fails these checks is reported on the S1C33 serial port, and the
boot continues on the built-in tree.

On the KV260 the loader sets the single 32-bit cell
``/cpus/cpu@0/clock-frequency`` to the core frequency in Hz. A missing or
zero value leaves the CPU clock unknown. The timer driver obtains MCLK
from the clock management unit independently. On the WikiReader the
processor and the timers share MCLK.

Entry from Grifo
================

Grifo, the WikiReader's launcher, enters the kernel as an application:
``%r6`` holds ``argc`` and ``%r7`` ``argv``, and the trap table base
(``TTBR``) is Grifo's. The kernel uses a built-in device tree
(``CONFIG_BUILTIN_DTB_NAME``, or without an MMU the one that matches the
board registers), takes the memory size from the S1C33E07
SDRAM controller's address configuration, and appends the arguments to
``CONFIG_CMDLINE``.

Entry without either
====================

Any other entry uses the built-in tree and memory size as above, with
``CONFIG_CMDLINE`` followed by ``loglevel=7 wr.selftest``.

Hardware state at entry
=======================

``_start`` reads the S1C33E07 LCD controller's display address and
internal-RAM registers and copies the kernel's hot sections into A0 RAM.
``c33_start`` writes the watchdog registers and prints to the first S1C33
serial channel before any driver runs. On a machine other than the
WikiReader, these are present at the S1C33E07 addresses: RAM from 0x0 to
0x5000 (A0 RAM and the internal video RAM joined to area 0), the serial
channel and watchdog as working registers, and LCD controller registers
that read as zero on a machine without that controller.
