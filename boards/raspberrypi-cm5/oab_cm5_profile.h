/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OAB_RASPBERRYPI_CM5_PROFILE_H
#define OAB_RASPBERRYPI_CM5_PROFILE_H

#include "../../include/openarmboot/manifest.h"

static const struct oab_entry oab_cm5_entries[] = {
    {
        .id = "raspios",
        .title = "Raspberry Pi OS",
        .type = OAB_ENTRY_LINUX,
        .role = OAB_ROLE_PRIMARY,
        .enabled = true,
        .path = "EFI/OpenArmBoot/raspios.efi",
        .persistent = true,
        .guard = OAB_GUARD_AUTO,
    },
    {
        .id = "ubuntu",
        .title = "Ubuntu",
        .type = OAB_ENTRY_LINUX,
        .role = OAB_ROLE_PRIMARY,
        .enabled = true,
        .path = "EFI/OpenArmBoot/ubuntu.efi",
        .persistent = true,
        .guard = OAB_GUARD_AUTO,
    },
#ifdef OAB_CM5_LINUX_CONSOLE
    {
        .id = "omarchy",
        .title = "Omarchy",
        .type = OAB_ENTRY_LINUX,
        .role = OAB_ROLE_PRIMARY,
        .enabled = true,
        .path = "config.txt",
        .persistent = true,
        .guard = OAB_GUARD_AUTO,
    },
#endif
};

static const struct oab_manifest oab_cm5_manifest = {
    .version = OAB_MANIFEST_VERSION,
    .boot = {
        .default_id = "raspios",
        .timeout_sec = 30,
        .picker_mode = OAB_PICKER_GRAPHICAL,
        .guard_timeout_sec = 180u,
        .guard_max_fails = 2u,
    },
    .control = {
        .backend = OAB_BACKEND_ESP_FILE,
        .esp_control_path = "EFI/OpenArmBoot/oabc.bin",
    },
    .entries = oab_cm5_entries,
    .entry_count = sizeof(oab_cm5_entries) / sizeof(oab_cm5_entries[0]),
};

#endif
