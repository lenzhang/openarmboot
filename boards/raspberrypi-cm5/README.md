# Raspberry Pi CM5 / TypixDeck

For a clean standalone installation, see the
[TypixDeck Ubuntu Desktop image builder](ubuntu/README.md).

The CM5 profile runs as an AArch64 UEFI application. The chain is Raspberry
Pi EEPROM → CM5-compatible UEFI firmware → OpenArmBoot → a Linux EFI loader.
The stock Raspberry Pi bootloader does not run the OpenArmBoot EFI application
on its own.

## Build

In an EDK II workspace with this repository's `edk2/` directory on
`PACKAGES_PATH`, build with:

```sh
build -a AARCH64 -b RELEASE -t GCC -p OpenArmBootPkg/OpenArmBootPkg.dsc \
  -D OPENARMBOOT_CM5=TRUE
```

Copy `Build/OpenArmBootPkg/RELEASE_GCC/AARCH64/OpenArmBootApp.efi` to
`EFI/OpenArmBoot/OpenArmBootApp.efi` on the experimental firmware volume.
The two entries are compiled from [oab_cm5_profile.h](oab_cm5_profile.h).

| ID | Loader path on a UEFI-visible FAT volume |
|---|---|
| `raspios` (default) | `EFI/OpenArmBoot/raspios.efi` |
| `ubuntu` | `EFI/OpenArmBoot/ubuntu.efi` |

Supply an AArch64 GRUB or a self-contained EFI loader for each OS, with that
OS's kernel, DTB, initramfs and root-partition configuration. Keep each configured
loader path unique across the attached volumes. UEFI must expose those volumes
through Simple File System for the picker to find them.

## Boot control

The application reads `EFI/OpenArmBoot/oabc.bin` from the volume it was
loaded from. When Linux mounts that same volume, the existing CLI can control
the picker. In these commands, `/mnt/openarmboot-esp` is the mount point of
the volume containing the picker:

```sh
esp=/mnt/openarmboot-esp/EFI/OpenArmBoot/oabc.bin
armbootctl --backend esp-file --state-file "$esp" status
sudo armbootctl --backend esp-file --state-file "$esp" next ubuntu
```

After a Linux entry reaches its health milestone, confirm it with
`sudo armbootctl --backend esp-file --state-file "$esp" health-confirm`.
The firmware flushes and reads back updates. An interrupted FAT write may
leave a corrupt record, which the picker will refuse. The application volume
must be writable for one-shot consumption and guarded launch.

## TypixDeck bring-up

Keep the native Raspberry Pi OS recovery TF card available. Use a separate
test medium with CM5-compatible UEFI firmware and start the picker from its
UEFI Shell. Use HDMI and a USB keyboard for the first boot. Confirm that the
firmware can see both storage devices, then verify each EFI loader and its
Linux root mount. The TypixDeck display, touch and backlight overlays from
Raspberry Pi OS need separate validation under the UEFI boot chain.

`make test` exercises the shared CM5 profile and the one-shot handoff between
`armbootctl` and the picker simulator.

## Built-in TypixDeck screen

### Before the operating system root is mounted

The early Linux frontend uses the TypixDeck kernel and an initramfs to drive the
internal DPI display and keyboard. The picker runs before the installed systems
mount their root filesystems. Choosing Raspberry Pi OS continues the existing
boot. Choosing Ubuntu requests boot target 3 on the original MBR layout.
On the GPT layout, add `openarmboot.gpt=1` to the picker kernel command line.
The Raspberry Pi bootloader then uses the order of EFI System partitions,
so Ubuntu on partition 3 uses boot target 2. The
[Omarchy profile](omarchy/README.md) can add a third boot target on GPT.

The internal framebuffer displays the system cards and **Options**. Use the
arrow keys and Enter, or select Raspberry Pi OS and Ubuntu directly with `1`
and `2`. Esc opens Options, which provides Return, Text mode, Restart and Power
off. The text picker remains available when the framebuffer cannot be opened.
The menu waits 30 seconds before booting Raspberry Pi OS by default. Navigation
stops the automatic countdown. A board image can add distribution icons as
`/usr/share/openarmboot/icons/raspios.rgba` and `ubuntu.rgba` in the initramfs.
The reference build includes neutral icons and documents the
[icon format](../../edk2/OpenArmBootPkg/README.md#graphical-picker-example).

Build `make cm5-early-console` on ARM64 Linux and place the static executable at
`/usr/bin/openarmboot-cm5-early` in a copy of the matching TypixDeck initramfs.
Install `initramfs-menu.sh` at `/scripts/init-premount/openarmboot` and invoke it
from `/scripts/init-premount/ORDER` before the existing hooks. Use a separate
kernel command line with `openarmboot.early=1` and the Raspberry Pi OS root.
The script continues that boot if the panel or keyboard is unavailable. The boot
log remains available at `/run/openarmboot-early.log` after Raspberry Pi OS starts.

On the early test configuration, set `disable_splash=1` in the firmware config
and use `logo.nologo plymouth.enable=0` without `splash` on the kernel command
line. Test the separate boot configuration with `sudo reboot "0 tryboot"` before
making it the default. Keep a copy of the working Raspberry Pi boot configuration.

### Before the Raspberry Pi OS login screen

The Linux console frontend reuses the CM5 picker on the internal DPI screen and
USB keyboard after the Raspberry Pi OS kernel has brought up those devices.
It runs before the Raspberry Pi OS login screen. On the validated NVMe layout,
Raspberry Pi OS boots from partition 1 and Ubuntu boots from partition 3.
Selecting Raspberry Pi OS continues the active boot. Selecting Ubuntu requests
partition 3 for one reboot. The menu defaults to Raspberry Pi OS after 30 seconds.

From the Raspberry Pi OS installation on the NVMe drive:

```sh
make cm5-console
sudo install -D -m 0755 build/openarmboot-cm5-console /usr/local/libexec/openarmboot-cm5-console
sudo install -m 0644 boards/raspberrypi-cm5/openarmboot-console.service /etc/systemd/system/
sudo systemctl enable openarmboot-console.service
```

Press `1` for Raspberry Pi OS or `2` for Ubuntu. The arrow keys and Enter also
work. `journalctl -u openarmboot-console.service -b` shows the service status.
Run `sudo systemctl disable openarmboot-console.service` to skip the menu on
future boots.
