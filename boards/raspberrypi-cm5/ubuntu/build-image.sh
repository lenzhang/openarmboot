#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail

if [[ $# -lt 1 || $# -gt 3 || ${1:-} == --help ]]; then
    printf 'Usage: sudo %s OUTPUT.img [UBUNTU.img.xz [TYPIXDECK.img.xz]]\n' "$0"
    exit "$(( $# == 1 ? 0 : 2 ))"
fi
if [[ $(uname -s) != Linux || $EUID != 0 ]]; then
    echo "Run on Linux as root. The builder mounts partitions inside image files."
    exit 1
fi

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
out=$(realpath -m -- "$1")
if [[ $out != *.img || -e $out || -L $1 || ! -d $(dirname -- "$out") ]]; then
    echo "Choose a new .img file inside an existing directory."
    exit 1
fi

ubuntu_name=ubuntu-26.04.1-preinstalled-desktop-arm64+raspi.img.xz
typix_name=raspios-trixie-arm64-typixdeck.img.xz
ubuntu_base=https://cdimage.ubuntu.com/releases/26.04.1/release
typix_base=https://github.com/TypixNode/pi-gen/releases/download/typixdeck-build-20261125-aef95bf
kernel=6.18.44-dwc2fix+
work=$(mktemp -d -- "$(dirname -- "$out")/.typixdeck-image.XXXXXXXX")
ubuntu_loop=
typix_loop=

cleanup()
{
    local status=$?
    trap - EXIT
    for target in ubuntu-boot ubuntu-root typix-boot typix-root; do
        if mountpoint -q "$work/$target" && ! umount -- "$work/$target"; then
            printf 'Could not unmount %s. Temporary files kept at %s.\n' "$target" "$work" >&2
            exit 1
        fi
    done
    if [[ -n $ubuntu_loop ]]; then losetup -d "$ubuntu_loop"; fi
    if [[ -n $typix_loop ]]; then losetup -d "$typix_loop"; fi
    rm -rf -- "$work"
    exit "$status"
}
trap cleanup EXIT

source_image()
{
    local supplied=$1 url=$2 digest=$3 path
    path=${supplied:-"$work/${url##*/}"}
    if [[ -z $supplied ]]; then
        curl --fail --location --retry 3 --output "$path" "$url"
    fi
    if ! printf '%s  %s\n' "$digest" "$path" | sha256sum --check --status; then
        printf 'Input checksum failed: %s\n' "$path" >&2
        return 1
    fi
    printf '%s\n' "$path"
}

# Docker's Linux VM exposes the parent loop nodes. The kernel publishes the
# partition numbers in sysfs even when the VM has no udev inside the container.
wait_for_partitions()
{
    local loop=$1 number node sysdev major minor attempt
    for number in 1 2; do
        node=${loop}p${number}
        sysdev=/sys/class/block/${node##*/}/dev
        for ((attempt = 0; attempt < 20; ++attempt)); do
            if [[ -r $sysdev ]]; then break; fi
            sleep 0.2
        done
        if [[ ! -b $node ]]; then
            IFS=: read -r major minor < "$sysdev"
            mknod -m 600 "$node" b "$major" "$minor"
        fi
    done
}

ubuntu_xz=$(source_image "${2:-}" "$ubuntu_base/$ubuntu_name" \
    8216f54cc1df2fcf7de37530a7edccdd200abd7dcfbc5d4f0407df7513544d6a)
typix_xz=$(source_image "${3:-}" "$typix_base/$typix_name" \
    81fff3430c3e43ff1ad8a908185ce4649ac7c7d8b4f5a1045cd23b0f5a7c6b4b)

echo "Extracting and checking both upstream images."
xz -T2 -dc -- "$ubuntu_xz" | dd of="$work/ubuntu.img" bs=4M conv=sparse status=none
xz -T2 -dc -- "$typix_xz" | dd of="$work/typix.img" bs=4M conv=sparse status=none

# Give the private output copy its own MBR disk ID. This leaves both source
# images untouched and makes the kernel command line specific to this output.
python3 - "$work/ubuntu.img" <<'PY'
import secrets
import sys

with open(sys.argv[1], "r+b") as image:
    mbr = image.read(512)
    if mbr[510:512] != b"\x55\xaa" or mbr[450] not in (0x0B, 0x0C) or mbr[466] != 0x83:
        raise SystemExit("Unexpected Ubuntu disk layout")
    image.seek(440)
    image.write(secrets.randbits(32).to_bytes(4, "little"))
PY

for target in ubuntu-boot ubuntu-root typix-boot typix-root; do
    mkdir -- "$work/$target"
done
typix_loop=$(losetup --find --show --read-only --partscan "$work/typix.img")
ubuntu_loop=$(losetup --find --show --partscan "$work/ubuntu.img")
wait_for_partitions "$typix_loop"
wait_for_partitions "$ubuntu_loop"

boot=$work/ubuntu-boot
rootfs=$work/ubuntu-root
mount -t vfat -o ro "${typix_loop}p1" "$work/typix-boot"
mount -t ext4 -o ro,noload "${typix_loop}p2" "$work/typix-root"
mount -t vfat "${ubuntu_loop}p1" "$boot"
mount -t ext4 "${ubuntu_loop}p2" "$rootfs"
grep -qx 'ID=ubuntu' "$rootfs/etc/os-release"
grep -q '^VERSION_ID="26.04"' "$rootfs/etc/os-release"

donor=$work/typix-boot
modules=$work/typix-root/usr/lib/modules/$kernel
test -d "$modules"
test -f "$donor/overlays/vc4-kms-dpi-3inch2-1024x768.dtbo"
test -f "$donor/overlays/gt911-touch-3inch2-1024x768.dtbo"

mkdir -- "$boot/typix"
cp -- "$donor"/bcm2712*.dtb "$donor/kernel-dwc2fix.img" "$donor/initramfs-dwc2fix" "$boot/typix/"
cp -R -- "$donor/overlays" "$boot/typix/"
cp -- "$script_dir/config.txt" "$boot/config.txt"
cp -a -- "$modules" "$rootfs/usr/lib/modules/"
rm -f -- "$rootfs/usr/lib/modules/$kernel/build" "$rootfs/usr/lib/modules/$kernel/source"
depmod -b "$rootfs" "$kernel"

donor_root=$work/typix-root
firmware=$donor_root/usr/lib/firmware
wifi_binary=$donor_root$(readlink -- "$donor_root/etc/alternatives/cyfmac43455-sdio.bin")
for name in \
    brcm/brcmfmac43455-sdio.{bin,clm_blob,txt} \
    brcm/brcmfmac43455-sdio.raspberrypi,5-compute-module.{bin,clm_blob,txt} \
    brcm/BCM4345C0.hcd brcm/BCM4345C0.raspberrypi,5-compute-module.hcd \
    regulatory.db regulatory.db.p7s
do
    source_file=$firmware/$name
    case $name in
        brcm/brcmfmac43455-sdio*.bin) source_file=$wifi_binary ;;
        regulatory.db*) source_file=$donor_root$(readlink -- "$donor_root/etc/alternatives/$name") ;;
    esac
    install -D -m 0644 "$source_file" "$rootfs/usr/lib/firmware/updates/$kernel/$name"
done

boot_id=$(blkid -s PARTUUID -o value "${ubuntu_loop}p1")
root_id=$(blkid -s PARTUUID -o value "${ubuntu_loop}p2")
python3 - "$rootfs" "$boot" "$boot_id" "$root_id" <<'PY'
from pathlib import Path
import re
import sys

root, boot = map(Path, sys.argv[1:3])
boot_id, root_id = sys.argv[3:]
args = (boot / "current/cmdline.txt").read_text().split()
if sum(arg.startswith("root=") for arg in args) != 1:
    raise SystemExit("Unexpected Ubuntu kernel command line")
args = [
    f"root=PARTUUID={root_id}" if arg.startswith("root=") else arg
    for arg in args if arg != "splash"
]
(boot / "typix/cmdline.txt").write_text(" ".join(args + ["logo.nologo", "plymouth.enable=0"]) + "\n")

fstab = root / "etc/fstab"
ids = {"/": root_id, "/boot/firmware": boot_id}
lines = fstab.read_text().splitlines(keepends=True)
for i, line in enumerate(lines):
    fields = line.split()
    if not line.lstrip().startswith("#") and len(fields) > 1 and fields[1] in ids:
        lines[i] = re.sub(r"^\s*\S+", "PARTUUID=" + ids.pop(fields[1]), line, count=1)
if ids:
    raise SystemExit("Unexpected Ubuntu mount table")
fstab.write_text("".join(lines))
PY

sync -f "$rootfs"
sync -f "$boot"
umount -- "$rootfs" "$boot"
losetup -d "$ubuntu_loop"
ubuntu_loop=
chmod 0644 "$work/ubuntu.img"
ln -- "$work/ubuntu.img" "$out"
printf 'Built %s\n' "$out"
