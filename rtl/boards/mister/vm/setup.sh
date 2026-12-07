#!/bin/sh
# Build the Quartus container image in the mister-quartus VM and install
# Quartus Prime Lite 17.0.2 with Cyclone V support into /opt/intelFPGA_lite
# on the VM disk. The installers come from Quartus-lite-17.0.2.602-linux.tar
# in /tmp/mister-quartus: the 17.0.0 base (QuartusLiteSetup-17.0.0.595),
# the Cyclone V device file (cyclonev-17.0.0.595.qdz, installed with the
# base from the same directory) and the 17.0.2 update (QuartusSetup-17.0.2.602).
set -eu
vm=mister-quartus
here=$(cd "$(dirname "$0")" && pwd)
dl=/tmp/mister-quartus
base=QuartusLiteSetup-17.0.0.595-linux.run
devices=cyclonev-17.0.0.595.qdz
update=QuartusSetup-17.0.2.602-linux.run

if [ ! -f "$dl/$base" ] || [ ! -f "$dl/$devices" ] || [ ! -f "$dl/$update" ]; then
    tar -xf "$dl/Quartus-lite-17.0.2.602-linux.tar" -C "$dl" --strip-components=1 \
        "components/$base" "components/$devices" "components/$update"
fi

# The installers are packed static executables that fail under Rosetta
# ("bss_size overflow"), so they run under qemu's x86-64 user-mode
# emulator. Its binfmt handler is disabled again so that Quartus itself
# runs under Rosetta.
limactl shell "$vm" sh -c 'command -v qemu-x86_64-static >/dev/null ||
    { sudo apt-get update -qq && sudo DEBIAN_FRONTEND=noninteractive apt-get install -y qemu-user-static; }
    sudo sed -i "s/^:/#:/" /usr/lib/binfmt.d/qemu-x86_64.conf
    [ ! -e /proc/sys/fs/binfmt_misc/qemu-x86_64 ] || echo 0 | sudo tee /proc/sys/fs/binfmt_misc/qemu-x86_64 >/dev/null'
limactl shell "$vm" sudo nerdctl build --platform=linux/amd64 -t quartus-env -f - "$here" < "$here/Containerfile"
limactl shell "$vm" sudo mkdir -p /opt/intelFPGA_lite
# install LOG INSTALLER ARGS...: the installer process stays at 40% CPU
# under qemu after writing "Log finished" to its log, so the container is
# stopped once that line appears.
install() {
    log=/opt/intelFPGA_lite/17.0/logs/$1
    shift
    limactl shell --workdir / "$vm" sh -c '
        log=$1 dl=$2; shift 2
        sudo rm -f "$log"
        id=$(sudo nerdctl run -d --rm --platform=linux/amd64 \
            -v /opt/intelFPGA_lite:/opt/intelFPGA_lite -v "$dl:$dl" \
            -v /usr/bin/qemu-x86_64-static:/usr/bin/qemu-x86_64-static \
            --entrypoint /usr/bin/qemu-x86_64-static quartus-env "$@")
        until sudo grep -q "^Log finished" "$log" 2>/dev/null; do
            sudo nerdctl ps -q --no-trunc | grep -q "$id" || break
            sleep 10
        done
        sudo nerdctl kill "$id" >/dev/null 2>&1 || true
        grep "Installation completed" "$log"' sh "$log" "$dl" "$@"
}
install quartus-17.0.0.595-linux-install.log "$dl/$base" --mode unattended --unattendedmodeui none \
    --installdir /opt/intelFPGA_lite/17.0 --disable-components quartus_help,modelsim_ase,modelsim_ae
install quartus-17.0.2.602-linux-install.log "$dl/$update" --mode unattended --unattendedmodeui none \
    --installdir /opt/intelFPGA_lite/17.0
limactl shell "$vm" sh -c 'ls /opt/intelFPGA_lite/17.0/quartus/bin/quartus_sh && ls /opt/intelFPGA_lite/17.0/quartus/common/devinfo | grep -i cyclonev'
