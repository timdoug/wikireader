#!/usr/bin/env python3
"""Log the KV260 serial console and pass input from a FIFO to it.

  serial-console.py PORT LOG FIFO

PORT is the second interface of the USB serial adapter on the board, for
example /dev/cu.usbserial-XFL1MMP5DWUW1 on a Mac, at 115200 baud. Text
written to FIFO goes to the console: printf 'root\r' > FIFO.
"""
import os
import select
import sys
import termios
import tty

port, log_path, fifo_path = sys.argv[1:4]
fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
attrs = termios.tcgetattr(fd)
attrs[4] = attrs[5] = termios.B115200
attrs[2] |= termios.CLOCAL | termios.CREAD
termios.tcsetattr(fd, termios.TCSANOW, attrs)

if not os.path.exists(fifo_path):
    os.mkfifo(fifo_path)
# Held open for writing too, so the read end stays open between writers.
fifo = os.open(fifo_path, os.O_RDWR | os.O_NONBLOCK)
log = open(log_path, 'ab', buffering=0)

while True:
    ready, _, _ = select.select([fd, fifo], [], [])
    if fd in ready:
        data = os.read(fd, 4096)
        if data:
            log.write(data)
    if fifo in ready:
        data = os.read(fifo, 4096)
        if data:
            os.write(fd, data)
