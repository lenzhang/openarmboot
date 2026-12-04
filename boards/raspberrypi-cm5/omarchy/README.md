# Omarchy on TypixDeck CM5

The community [Omarchy Pi port](https://github.com/linyiru/omarchy-pi)
brings Arch Linux ARM and Hyprland to Raspberry Pi 5. TypixDeck needs its
RP1 DPI, touch, backlight and DWC2 configuration. The TypixDeck kernel
builds Btrfs as a module. An Omarchy initramfs for that kernel must include
Btrfs and the NVMe driver before it can mount the `@` root subvolume.

## Built-in screen

Run `python3 apply-small-screen.py` as the Omarchy owner on the Lua-based
version. It sets the 1024×768 DPI output to an 800×600 logical workspace,
enlarges the pointer and terminal text, and keeps the menu, workspaces,
clock, network, audio and power controls in the top bar.

## NVMe boot menu

The GPT layout puts the Raspberry Pi OS, Ubuntu and Omarchy EFI System
partitions at disk partitions 1, 3 and 5. The Pi EEPROM numbers those
three boot targets 1, 2 and 3. Set `openarmboot.gpt=1` on the Raspberry Pi OS
OpenArmBoot kernel command line to use those target numbers. Once Omarchy
boots independently, also set `openarmboot.omarchy=1` to show it in the
menu. Press `3` or use the arrow keys and Enter to boot it. The menu still
starts Raspberry Pi OS after 30 seconds.

TypixDeck desktop, touch and boot handoff require on-device verification.
