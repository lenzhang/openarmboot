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

The optional third entry expects the Omarchy boot filesystem on GPT
partition 5. Once partition 5 boots independently, add
`openarmboot.omarchy=1` to the Raspberry Pi OS OpenArmBoot kernel command
line. The built-in keyboard can choose the third entry with `3` or the
arrow keys and Enter. The menu still starts Raspberry Pi OS after 30 seconds.

TypixDeck desktop, touch and boot handoff require on-device verification.
