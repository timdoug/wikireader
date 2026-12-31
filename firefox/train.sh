#!/bin/sh
# Write the block counts for the optimized build to work/pgo, from the
# instrumented browser in work/obj-gen. Runs in the Linux VM:
#
#   limactl shell wr-linux /path/to/firefox/train.sh
#
# The browser starts in a window on Xvfb under qemu-c33 and opens pages of
# Mozilla's training set and one page over HTTPS. When every process is idle
# or after LIMIT seconds the window is closed, and each process writes the
# counts as it exits.
# Needs the Debian packages xvfb and xdotool.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=${WR_LINUX_GUEST_ROOT:-/home/$USER.guest/wr-linux}/firefox-root
pgo=$here/../spidermonkey/work/src/build/pgo
display=${DISPLAY_NUMBER:-:8}
mkdir -p "$root/opt" "$root/out"
# The browser runs as root there, and root has the files of an earlier session.
sudo rm -rf "$root/out/pgo" "$root/out/profile" "$root/opt/pgo"
mkdir "$root/out/pgo"
# The preferences of the packaged browser, and no question on closing.
mkdir "$root/out/profile"
{
	sed 's/^pref(/user_pref(/' "$here/defaults/kv260.js"
	echo 'user_pref("browser.warnOnQuit", false);'
	echo 'user_pref("services.settings.server", "data:,#remote-settings-dummy/v1");'
} >"$root/out/profile/user.js"
cp -R "$pgo" "$root/opt/pgo"
for page in blueprint/elements blueprint/forms blueprint/grid \
	blueprint/sample js-input/3d-thingy js-input/crypto-otp \
	js-input/sunspider/3d-raytrace js-input/sunspider/access-binary-trees \
	js-input/sunspider/crypto-md5 js-input/sunspider/date-format-xparb \
	js-input/sunspider/regexp-dna js-input/sunspider/string-tagcloud \
	js-input/sunspider/string-unpack-code; do
	set -- "$@" "file:///opt/pgo/$page.html"
done
Xvfb "$display" -screen 0 1024x768x24 -ac >/dev/null 2>&1 &
xvfb=$!
trap 'kill $xvfb' EXIT
OBJ=obj-gen "$here/qemu.sh" /usr/bin/env DISPLAY="$display" \
	LLVM_PROFILE_FILE=/out/pgo/%p-%m.profraw \
	/opt/firefox/firefox --no-remote --profile /out/profile "$@" https://news.ycombinator.com/ \
	>"$here/work/train.log" 2>&1 &
browser=$!
# Clock ticks of every process of the browser.
ticks() {
	for p in $(pgrep -f /opt/firefox/firefox); do
		cut -d' ' -f14,15 "/proc/$p/stat" 2>/dev/null || :
	done | awk '{t += $1 + $2} END {print t + 0}'
}
export DISPLAY="$display"
until xdotool search --onlyvisible --name Nightly >/dev/null 2>&1; do
	kill -0 $browser || exit 1
	sleep 1
done
# Idle: under half a processor over ten seconds, or LIMIT seconds (600).
last=$(ticks)
n=0
while [ $n -lt "${LIMIT:-600}" ] && sleep 10; do
	now=$(ticks)
	n=$((n + 10))
	echo "$n s, $((now - last)) ticks"
	[ $((now - last)) -ge 500 ] || break
	last=$now
done
n=0
while kill -0 $browser 2>/dev/null; do
	[ $n -lt 90 ] || { echo "the browser is still running" >&2; exit 1; }
	for w in $(xdotool search --onlyvisible --name Nightly 2>/dev/null); do
		[ $((n % 10)) -ne 0 ] || {
			echo "quit: $(xdotool getwindowname "$w")"
			xdotool windowfocus --sync "$w" key ctrl+q || :
		}
	done
	n=$((n + 1))
	sleep 1
done
ls "$root/out/pgo" | wc -l
rm -rf "$here/work/pgo"
cp -R "$root/out/pgo" "$here/work/pgo"
