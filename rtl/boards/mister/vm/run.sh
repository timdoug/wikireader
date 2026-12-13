#!/bin/sh
# Run a command in the amd64 Quartus container from the Mac:
#   rtl/boards/mister/vm/run.sh quartus_sh --flow compile WikiReader
#   rtl/boards/mister/vm/run.sh            (interactive shell)
# The repository and the current directory keep their Mac paths inside the
# container.
set -e
vm=mister-quartus
top=$(cd "$(dirname "$0")/../../../.." && pwd)
tty=
[ -t 0 ] && [ -t 1 ] && tty=-t
[ $# -gt 0 ] || set -- bash -l
exec limactl shell --workdir / "$vm" sh -c '
    top=$1 cwd=$2 tty=$3; shift 3
    exec sudo nerdctl run --rm -i $tty --platform=linux/amd64 \
        --user "$(id -u):$(id -g)" -e HOME=/tmp \
        -v /opt/intelFPGA_lite:/opt/intelFPGA_lite -v "$top:$top" \
        -w "$cwd" quartus-env "$@"' \
    sh "$top" "$PWD" "$tty" "$@"
