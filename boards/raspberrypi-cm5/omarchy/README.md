# Omarchy on TypixDeck CM5

The community [Omarchy Pi port](https://github.com/linyiru/omarchy-pi)
brings Arch Linux ARM and Hyprland to Raspberry Pi 5. The profile targets
the Lua-based Omarchy 4 desktop from the
[community Raspberry Pi 5 build](https://github.com/inteintegrity/omarchy-pi-raspberry-pi5).
TypixDeck uses its board kernel, device trees, RP1 DPI, touch, backlight and
DWC2 overlays. Include the board kernel's Btrfs module in the Omarchy
initramfs so it can mount the `@` root subvolume on NVMe.

## Built-in screen

Run `python3 apply-small-screen.py` as the Omarchy owner on the Lua-based
version. It sets the 1024×768 DPI output to a 768×576 logical workspace,
enlarges the pointer and terminal text, and keeps the menu, workspaces,
clock, network, audio, brightness and power controls in the top bar.
The power widget displays the battery percentage.

The tested community image used `wld0` for the built-in Broadcom wireless
device. A NetworkManager profile copied from another installation can match
the permanent Wi-Fi MAC address across interface names.

Omarchy's [Qt 6.12 palette fix](https://github.com/omacom/omarchy/pull/14553)
restores the bar colors on this older build. Omarchy 4.0.5 and later include
the fix. On the tested Quickshell build, setting `OverlayWindow.qml` to
`visible: shown` with all four anchors enabled let the application launcher
map at full size on the internal panel. Remove the content visibility binding
that gates drawing on the old 1×1 window size when applying this adjustment.

The internal audio device appears as TypixDeck UAC+CDC. Use matching
`pipewire`, `libpipewire`, `pipewire-audio` and `pipewire-pulse` packages
for the desktop volume controls and default audio output.

## NVMe boot menu

The GPT layout puts the Raspberry Pi OS, Ubuntu and Omarchy EFI System
partitions at disk partitions 1, 3 and 5. The Pi EEPROM numbers those
three boot targets 1, 2 and 3. Set `openarmboot.gpt=1` on the Raspberry Pi OS
OpenArmBoot kernel command line to use those target numbers. Once Omarchy
boots independently, also set `openarmboot.omarchy=1` to show it in the
menu. Press `3` or use the arrow keys and Enter to boot it. The menu still
starts Raspberry Pi OS after 30 seconds.

Raspberry Pi OS, Ubuntu Desktop and Omarchy were booted from this NVMe
layout on TypixDeck CM5. Omarchy brought up Hyprland on the internal DPI
panel, joined Wi-Fi and enumerated the built-in keyboard and Goodix touch
device.
