#!/bin/sh
# Installs the free Quartus II 11.0 Web Edition (the last free release with
# Cyclone I) in a Lima VM on an Apple silicon Mac:
#   setup-vm.sh /path/to/11.0_quartus_free_linux.sh
#
# The VM is Debian arm64. Quartus 11.0 ships only 32-bit x86 Linux binaries,
# which run through qemu-i386 user emulation (Rosetta translates only
# 64-bit code). The installer GUI is skipped: the members used here are
# extracted from the makeself archive and unpacked directly.
set -eu

installer=${1:?usage: setup-vm.sh /path/to/11.0_quartus_free_linux.sh}
installer=$(cd "$(dirname "$installer")" && pwd)/$(basename "$installer")
repo=$(cd "$(dirname "$0")/../../../.." && pwd)
vm=${QUARTUS_VM:-quartus11}
work=/private/tmp/q11
pkg=$work/pkg

members="linux common devinfo libraries lmf adm"

mkdir -p "$pkg"
for m in $members; do
    f=linux_installer/quartus_free/$m.gz
    [ -f "$pkg/$f" ] || (cd "$pkg" && sh "$installer" --tar xf "./$f")
done
f=devices/subscription/cyclone.qda
[ -f "$pkg/$f" ] || (cd "$pkg" && sh "$installer" --tar xf "./$f")

if ! limactl list -q | grep -qx "$vm"; then
    limactl create --name="$vm" --tty=false template:debian-13 \
        --cpus=6 --memory=8 --disk=30 --vm-type=vz \
        --set ".mounts=[{\"location\":\"$work\",\"writable\":true},{\"location\":\"$repo\",\"writable\":false}]"
fi
limactl start --tty=false "$vm" 2>/dev/null || true

limactl shell --workdir / "$vm" -- sh -eu -c "
sudo cloud-init status --wait >/dev/null 2>&1 || true
sudo dpkg --add-architecture i386
sudo apt-get update -qq
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq qemu-user-binfmt \
    libc6:i386 libstdc++6:i386 zlib1g:i386 libx11-6:i386 libxext6:i386 \
    libxrender1:i386 libxtst6:i386 libxi6:i386 libfreetype6:i386 \
    libfontconfig1:i386 libsm6:i386 libice6:i386 libuuid1:i386 \
    libncurses6:i386 libtinfo6:i386 >/dev/null

# 32-bit programs under qemu-user list a hashed ext4 directory as empty:
# the 64-bit hash offsets don't fit 32-bit getdents, and Tcl then fails to
# load tcllib. The tree goes on an ext4 image without hashed directories.
if ! mountpoint -q /opt/altera; then
    sudo truncate -s 4G /var/lib/altera.img
    sudo mkfs.ext4 -q -F -O ^dir_index -L altera /var/lib/altera.img
    sudo mkdir -p /opt/altera
    grep -q altera.img /etc/fstab ||
        echo '/var/lib/altera.img /opt/altera ext4 loop,noatime 0 2' | sudo tee -a /etc/fstab >/dev/null
    sudo systemctl daemon-reload
    sudo mount /opt/altera
    sudo chown \$(id -u):\$(id -g) /opt/altera
fi

q=/opt/altera/11.0/quartus
mkdir -p \$q
cd \$q
for m in $members; do
    gzip -dc $pkg/linux_installer/quartus_free/\$m.gz | tar xf -
done
python3 -I $repo/rtl/boards/onechipbook12/quartus/qda.py extract \
    $pkg/devices/subscription/cyclone.qda \$q
$repo/rtl/boards/onechipbook12/quartus/q11 quartus_sh --version | head -2
$repo/rtl/boards/onechipbook12/quartus/q11 quartus_sh --tcl_eval package require cmdline >/dev/null
"
echo "Quartus II 11.0 is installed in $vm:/opt/altera/11.0/quartus"
