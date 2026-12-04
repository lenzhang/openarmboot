#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent

cmdline=" $(cat /proc/cmdline) "
case "$cmdline" in
    *" openarmboot.early=1 "*) ;;
    *) exit 0 ;;
esac
set -- --early
case "$cmdline" in
    *" openarmboot.gpt=1 "*) set -- "$@" --gpt ;;
esac
case "$cmdline" in
    *" openarmboot.omarchy=1 "*) set -- "$@" --omarchy ;;
esac

# Debian's init-premount stage runs before the selected root is mounted.
modprobe -q vc4 || true
modprobe -q dwc2 || true
udevadm settle --timeout=4 || true

for attempt in 1 2 3 4; do
    if grep -qx connected /sys/class/drm/card*-DPI-*/status 2>/dev/null &&
        grep -q 'TypixDeck KeebDeck' /proc/bus/input/devices &&
        [ "$(cat /sys/class/tty/tty0/active)" = tty1 ] && [ -c /dev/tty1 ]; then
        printf '%s\n' 'Built-in display and keyboard ready before root mount' > /run/openarmboot-early.log
        /usr/bin/openarmboot-cm5-early "$@" </dev/tty1 >/dev/tty1 2>>/run/openarmboot-early.log ||
            printf '%s\n' 'Menu command failed, continuing to Raspberry Pi OS' >> /run/openarmboot-early.log
        exit 0
    fi
    sleep 1
done

printf '%s\n' 'Built-in display or keyboard unavailable, continuing to Raspberry Pi OS' > /run/openarmboot-early.log
exit 0
