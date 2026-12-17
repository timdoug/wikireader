#!/bin/sh
# Run the real openFPGALoader with libusb routed into the simulated firmware
# (build.sh first). Use -c dirtyJtag; SIM_BITLOG=FILE records every TDI bit
# shifted during XFER_WRITE.
here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
OSS="${here}/../../rtl/build/tools/oss-cad-suite"
exec /usr/bin/env DYLD_INSERT_LIBRARIES="${work}/sim/libdjsim.dylib" "${OSS}/libexec/openFPGALoader" "$@"
