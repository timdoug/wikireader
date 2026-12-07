#!/bin/sh
# The board's simulator: runs a test program under qemu-c33 (C33Q_QEMU)
# with SIGHUP ignored. DejaGnu runs the program on a pty, which is hung
# up when the program's first process exits; a child forked by the
# program, such as the one in gcov-pr86536.c or time-profiler-2.c, was
# then killed before the child wrote the profile data. With SIGHUP ignored, the pty stays open until
# the child exits, and the result is read after that.
trap '' HUP
exec "$C33Q_QEMU" "$@"
