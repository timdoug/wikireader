#!/bin/sh
set -eu
# The X test programs, for linux/x11/run.py, or with C33_LINUX_TARGET=
# c33mmu-linux-musl for kv260/tools/x11-test.py; WR_ARTIFACTS moves the
# results out of linux/artifacts.
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
work=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}
target=${C33_LINUX_TARGET:-c33-linux-musl}
tool=${C33_TOOLCHAIN_WORK:-$work/toolchain}/install/bin/$target-
staging=${WR_BUILDROOT_BUILD:-$work/buildroot-build}/staging
out=${WR_ARTIFACTS:-$root/linux/artifacts}/x11-tests
mkdir -p "$out"
"${tool}gcc" -Os -g -Wall -Wextra -Werror "$root/linux/x11/pty-check.c" \
    -o "$out/pty-check"
"${tool}gcc" --sysroot="$staging" -Os -g -Wall -Wextra -Werror \
    "$root/linux/x11/window-check.c" -L"$staging/usr/lib" \
    -Wl,-rpath-link,"$staging/usr/lib" -lX11 -o "$out/window-check"
if [ "$target" = c33mmu-linux-musl ]; then
    for bench in tile-bench move-bench compose-check term-bench; do
        "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            "$root/linux/x11/$bench.c" -L"$staging/usr/lib" \
            -Wl,-rpath-link,"$staging/usr/lib" -lX11 -o "$out/$bench"
    done
    "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
        "$root/linux/x11/drag-bench.c" -L"$staging/usr/lib" \
        -Wl,-rpath-link,"$staging/usr/lib" -lXtst -lX11 -o "$out/drag-bench"
    "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
        "$root/linux/x11/browser-bench.c" -L"$staging/usr/lib" \
        -Wl,-rpath-link,"$staging/usr/lib" -lXdamage -lXtst -lX11 -o "$out/browser-bench"
    for bench in shm-bench shape-bench; do
        "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            "$root/linux/x11/$bench.c" -L"$staging/usr/lib" \
            -Wl,-rpath-link,"$staging/usr/lib" -lXext -lX11 -o "$out/$bench"
    done
    if [ -f "$staging/usr/include/GL/glx.h" ]; then
        "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            "$root/linux/x11/glx-shm.c" -L"$staging/usr/lib" \
            -Wl,-rpath-link,"$staging/usr/lib" -lGL -lX11 -o "$out/glx-shm"
    fi
    if [ -f "$staging/usr/include/X11/extensions/Xrender.h" ]; then
        "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            "$root/linux/x11/render-glyphs.c" -L"$staging/usr/lib" \
            -Wl,-rpath-link,"$staging/usr/lib" -lXrender -lX11 -o "$out/render-glyphs"
    fi
    if [ -f "$staging/usr/include/X11/Xft/Xft.h" ]; then
        "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            -I"$staging/usr/include/freetype2" "$root/linux/x11/xft-bench.c" \
            -L"$staging/usr/lib" -Wl,-rpath-link,"$staging/usr/lib" \
            -lXft -lX11 -o "$out/xft-bench"
    fi
    if [ -f "$staging/usr/include/FL/Fl.H" ]; then
        "${tool}g++" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
            -I"$staging/usr/include/freetype2" "$root/linux/x11/width-bench.cc" \
            -L"$staging/usr/lib" -Wl,-rpath-link,"$staging/usr/lib" \
            -lfltk -lXft -lX11 -o "$out/width-bench"
    fi
    "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
        -I"$staging/usr/include/pixman-1" "$root/linux/x11/pix-bench.c" \
        -L"$staging/usr/lib" -Wl,-rpath-link,"$staging/usr/lib" \
        -pthread -lpixman-1 -o "$out/pix-bench"
    "${tool}gcc" --sysroot="$staging" -O2 -Wall -Wextra -Werror \
        -I"$staging/usr/include/libdrm" "$root/linux/x11/drm-bench.c" \
        -L"$staging/usr/lib" -Wl,-rpath-link,"$staging/usr/lib" \
        -ldrm -o "$out/drm-bench"
fi
