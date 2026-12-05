#!/bin/sh
# Run a command in the amd64 Vivado container from the Mac:
#   kv260/vm/run.sh vivado -mode batch -source build.tcl
#   VIVADO_CPUS=0.7 kv260/vm/run.sh vivado ...   (container CPU quota)
#   kv260/vm/run.sh            (interactive shell)
# The worktree, the current directory and /tmp/kv260-vivado keep their Mac
# paths inside the container.  /opt/Xilinx on the VM disk is /tools/Xilinx,
# and the container home (licence in ~/.Xilinx) is /opt/vivado-home.
# The container MAC address is fixed: the Vivado 2026.1 Basic licence is
# node-locked to it.
set -e
vm=kv260-vivado
mac=02:c3:3c:33:26:00
top=$(cd "$(dirname "$0")/../.." && pwd)
tty=
[ -t 0 ] && [ -t 1 ] && tty=-t
[ $# -gt 0 ] || set -- bash -l
exec limactl shell --workdir / "$vm" sh -c '
    top=$1 cwd=$2 tty=$3 mac=$4 cpus=$5; shift 5
    set -- --platform=linux/amd64 \
        --mac-address "$mac" --hostname kv260-vivado \
        --user "$(id -u):$(id -g)" -e HOME=/opt/vivado-home \
        -v /opt/Xilinx:/tools/Xilinx -v /opt/vivado-home:/opt/vivado-home \
        -v "$top:$top" -v /tmp/kv260-vivado:/tmp/kv260-vivado \
        -w "$cwd" vivado-env "$@"
    if [ -n "$cpus" ]; then set -- --cpus "$cpus" "$@"; fi
    exec sudo nerdctl run --rm -i $tty "$@"' \
    sh "$top" "$PWD" "$tty" "$mac" "${VIVADO_CPUS:-}" "$@"
