#!/bin/sh
# Build the host-side simulations from the patched firmware sources (run
# ../fetch.sh first). Outputs go to $BL702_WORK/sim (default /tmp/bl702-fw/sim):
#
#   libdjsim.dylib     dirtyjtag.c + jtag_gpio.c behind a libusb interposer,
#                      driving a GW2A-18 TAP model (tap.c); run through ofl.sh
#   uart_test_orig     uart_bridge.c from upstream against the FPGA console model
#   uart_test_fixed    the patched uart_bridge.c against the same model
#   isp_host           the flasher command handler (../flasher/src/isp.c) on a pty
#   sha_check          SHA-256 vectors for ../flasher/src/sha256.c
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
dj="${work}/bl616_dirtyjtag"
FW="${dj}/src"
FL="${here}/../flasher/src"
OSS="${here}/../../rtl/build/tools/oss-cad-suite"
out="${work}/sim"

[ -d "${FW}" ] || { echo "${FW} is missing; run ${here}/../fetch.sh" >&2; exit 1; }
mkdir -p "${out}"
cd "${here}"

python3 -I make_sim_jtag_gpio.py "${FW}/jtag_gpio.c" "${out}/jtag_gpio_sim.c"
cc -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-int-to-pointer-cast -DBL702 \
   -I stubs -I stubs_uart -I . -I "${FW}" -dynamiclib -o "${out}/libdjsim.dylib" \
   usb_sim.c tap.c "${out}/jtag_gpio_sim.c" "${FW}/dirtyjtag.c" "${OSS}/lib/libusb-1.0.0.dylib"

git -C "${dj}" show HEAD:src/uart_bridge.c > "${out}/uart_bridge_orig.c"
for rev in orig fixed; do
	case ${rev} in
	orig)  src="${out}/uart_bridge_orig.c" ;;
	fixed) src="${FW}/uart_bridge.c" ;;
	esac
	cc -g -Wall -Wno-unused-parameter -DBL702 -I stubs -I stubs_uart -I "${FW}" \
	   -include stdbool.h -include stubs/bflb_gpio.h -include stubs_uart/FreeRTOS.h \
	   -o "${out}/uart_test_${rev}" uart_test.c "${src}"
done

cc -O1 -g -Wall -Wextra -I "${FL}" -o "${out}/isp_host" flash/isp_host.c "${FL}/isp.c" "${FL}/sha256.c"
cc -O1 -I "${FL}" -o "${out}/sha_check" flash/sha_check.c "${FL}/sha256.c"
