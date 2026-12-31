#!/bin/sh
# Run the packaged browser in a window on the MMU kernel in wremu-kv260.
#
#   ./guest.sh URL [firefox options...]
#
# WR_KV260 is the directory of vmlinux, linux.img (built with GTK 3) and
# kv260.dtb. Every SHOT seconds (30) a screenshot goes to work/window-N.ppm,
# until TIMEOUT (900). INSTALL=HOST:GUEST adds a file, GUEST_ENV has variables
# for the browser, and COMMAND replaces the command that starts the session.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$here/..
tc=$root/host-tools/toolchain-c33/work
lib=$tc/llvm-sysroot-mmu
dir=${WR_KV260:-$root/linux/artifacts/kv260-mmu/gtk}
work=$here/work
fifo=$work/control
cat > "$work/xfirefox" <<EOF
#!/bin/sh
export LD_LIBRARY_PATH=/opt/firefox HOME=/root ${GUEST_ENV:-}
fluxbox >/dev/null 2>&1 &
exec /opt/firefox/firefox --no-remote $(printf "'%s' " "$@")
EOF
rm -f "$fifo" "$work"/window-*.ppm
mkfifo "$fifo"
(
	exec 3<>"$fifo"
	n=0
	while sleep "${SHOT:-30}"; do
		n=$((n + 1))
		echo "s $work/window-$n.ppm" >&3
	done
) &
shots=$!
trap 'kill $shots 2>/dev/null; rm -f "$fifo"' EXIT
python3 "$root/kv260/tools/guest-run.py" --disk "$dir/linux.img" \
	--kernel "$dir/vmlinux" --dtb "$dir/kv260.dtb" --grow 512 \
	--ram "${RAM:-2048}" --slirp --control "$fifo" --fast-poweroff \
	--timeout "${TIMEOUT:-900}" \
	--install "$work/obj/dist/firefox:/opt/firefox" \
	--install "$work/xfirefox:/usr/bin/xfirefox" \
	${INSTALL:+--install "$INSTALL"} \
	--install "$lib/usr/lib/libc++.so.1:/usr/lib/libc++.so.1" \
	--install "$lib/usr/lib/libc++abi.so.1:/usr/lib/libc++abi.so.1" \
	--install "$lib/usr/lib/libunwind.so.1:/usr/lib/libunwind.so.1" \
	--install "$lib/lib/libclang_rt.atomic.so:/usr/lib/libclang_rt.atomic.so" \
	"${COMMAND:-startx /usr/bin/xfirefox}"
