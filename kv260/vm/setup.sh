#!/bin/sh
# Create and start the kv260-vivado Lima VM and build the amd64 Vivado
# container image in it. Safe to rerun.
set -e
vm=kv260-vivado
dir=$(cd "$(dirname "$0")" && pwd)
mkdir -p /tmp/kv260-vivado

limactl list -q | grep -qx "$vm" || limactl create --tty=false --name="$vm" "$dir/vivado.yaml"
limactl list "$vm" --format '{{.Status}}' | grep -qx Running || limactl start "$vm"

limactl shell --workdir / "$vm" sh -c '
    set -e
    sudo install -d -o "$(id -u)" -g "$(id -g)" /opt/Xilinx /opt/vivado-home
    # Vivado implementation peaks above the 12 GiB of RAM on large designs.
    if [ ! -f /swapfile ]; then
        sudo fallocate -l 16G /swapfile && sudo chmod 600 /swapfile
        sudo mkswap /swapfile >/dev/null
        echo "/swapfile none swap sw 0 0" | sudo tee -a /etc/fstab >/dev/null
    fi
    swapon --show=NAME --noheadings | grep -qx /swapfile || sudo swapon /swapfile
    test "$(sudo nerdctl run --rm --platform=linux/amd64 ubuntu:22.04 uname -m)" = x86_64
    sudo nerdctl build --platform=linux/amd64 -t vivado-env -f "$1/Containerfile" "$1"'  sh "$dir"
echo "kv260-vivado ready; installers go in /tmp/kv260-vivado"
