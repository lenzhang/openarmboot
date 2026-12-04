# TypixDeck CM5 · Ubuntu 26.04.1 LTS Desktop

This builder produces a flashable ARM64 disk image for TypixDeck with a
Raspberry Pi Compute Module 5. It combines the official Ubuntu Desktop image
for Raspberry Pi with TypixNode's CM5 kernel, device trees, overlays and
firmware for the 1024×768 panel, touch, backlight, battery gauge, fan and USB
devices. The first boot uses Ubuntu's setup to create the owner's account.

## Build the image

Use a Linux host with Bash, Python 3, curl, xz, kmod and loop-device support.
Allow at least 25 GB of free space in the output directory. Run from this
directory or from the unpacked GitHub release asset.

```sh
sudo bash build-image.sh typixdeck-ubuntu-26.04.1-desktop.img
```

The script downloads and checks both upstream images against pinned SHA-256
digests. To reuse local copies, pass them after the output path.

```sh
sudo bash build-image.sh typixdeck-ubuntu-26.04.1-desktop.img \
  ubuntu-26.04.1-preinstalled-desktop-arm64+raspi.img.xz \
  raspios-trixie-arm64-typixdeck.img.xz
```

Select **Use custom** in Raspberry Pi Imager and choose the generated
`.img` and a spare storage device. Imager writes the entire selected device.
For installation alongside Raspberry Pi OS, see the TypixDeck dual-boot guide
in the repository's CM5 board documentation.
[TypixDeck dual-boot guide](https://github.com/lenzhang/openarmboot/blob/main/boards/raspberrypi-cm5/README.md#built-in-typixdeck-screen)

## Validation and sources

The board kernel and settings are based on the Ubuntu Desktop installation
booted from NVMe on TypixDeck CM5. The builder assembles a clean image from
upstream files. The release contains the build script, configuration and
checksums.

- [Ubuntu 26.04.1 LTS Raspberry Pi images](https://cdimage.ubuntu.com/releases/26.04.1/release/)
- [TypixNode donor image and source](https://github.com/TypixNode/pi-gen/releases/tag/typixdeck-build-20261125-aef95bf)
