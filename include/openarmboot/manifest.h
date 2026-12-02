/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Spec 01 — Declarative Manifest & Policy Types (C11 Freestanding).
 *
 * Mirrors `schema/armboot.v1.schema.json` and Spec 01 §4 semantic invariants.
 * Pure freestanding C11, zero heap allocation, zero libc dependency.
 */
#ifndef OPENARMBOOT_MANIFEST_H
#define OPENARMBOOT_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OAB_MANIFEST_VERSION        1u
#define OAB_MANIFEST_MAX_BYTES      65536u
#define OAB_MANIFEST_MAX_ENTRIES    64u
#define OAB_ID_MAX_LEN              64u
#define OAB_TITLE_MAX_LEN           128u
#define OAB_PATH_MAX_LEN            256u
#define OAB_DEFAULT_GUARD_TIMEOUT_S 180u
#define OAB_MIN_GUARD_TIMEOUT_S     60u
#define OAB_DEFAULT_GUARD_MAX_FAILS 2u
#define OAB_DEFAULT_LOW_BATT_MV     3600u

enum oab_arch {
    OAB_ARCH_UNKNOWN = 0,
    OAB_ARCH_AARCH64 = 1,
    OAB_ARCH_X86_64  = 2,
    OAB_ARCH_RISCV64 = 3
};

enum oab_picker_mode {
    OAB_PICKER_GRAPHICAL = 0,
    OAB_PICKER_TEXT      = 1,
    OAB_PICKER_SILENT    = 2
};

enum oab_control_backend {
    OAB_BACKEND_UEFI_NVRAM = 0,
    OAB_BACKEND_SDAM_V2    = 1,
    OAB_BACKEND_PSTORE     = 2,
    OAB_BACKEND_ESP_FILE   = 3
};

enum oab_entry_type {
    OAB_ENTRY_XNU     = 0,
    OAB_ENTRY_LINUX   = 1,
    OAB_ENTRY_EFI     = 2,
    OAB_ENTRY_WINDOWS = 3,
    OAB_ENTRY_ANDROID = 4,
    OAB_ENTRY_ACTION  = 5
};

enum oab_entry_role {
    OAB_ROLE_PRIMARY     = 0,
    OAB_ROLE_ROLLBACK    = 1,
    OAB_ROLE_DIAGNOSTIC  = 2,
    OAB_ROLE_MAINTENANCE = 3,
    OAB_ROLE_TOOL        = 4
};

enum oab_action_kind {
    OAB_ACTION_NONE     = 0,
    OAB_ACTION_ANDROID  = 1,
    OAB_ACTION_TOOLS    = 2,
    OAB_ACTION_SHUTDOWN = 3,
    OAB_ACTION_RESET    = 4,
    OAB_ACTION_FASTBOOT = 5
};

enum oab_guard_policy {
    OAB_GUARD_AUTO   = 0,
    OAB_GUARD_ALWAYS = 1,
    OAB_GUARD_NEVER  = 2
};

/* Manifest validation error codes (0 = valid). */
enum oab_manifest_error {
    OAB_MERR_OK                   = 0,
    OAB_MERR_BAD_VERSION          = 1,
    OAB_MERR_NO_ENTRIES           = 2,
    OAB_MERR_DUPLICATE_ID         = 3,
    OAB_MERR_DEFAULT_NOT_FOUND    = 4,
    OAB_MERR_DEFAULT_DISABLED     = 5,
    OAB_MERR_DEFAULT_IS_ROLLBACK  = 6,
    OAB_MERR_BAD_GUARD_TIMEOUT    = 7,
    OAB_MERR_SDAM_OFFSET_COLLIDE  = 8,
    OAB_MERR_UNSAFE_PATH          = 9,
    OAB_MERR_WINDOWS_GUARD_ALWAYS = 10,
    OAB_MERR_NONPERSIST_GUARD     = 11,
    OAB_MERR_BAD_ROLLBACK_REF     = 12,
    OAB_MERR_MISSING_PATH         = 13,
    OAB_MERR_MISSING_ACTION       = 14
};

struct oab_boot_config {
    const char          *default_id;
    int32_t              timeout_sec;
    enum oab_picker_mode picker_mode;
    bool                 auto_detect_windows;
    uint32_t             guard_timeout_sec;
    uint8_t              guard_max_fails;
    uint16_t             low_battery_mv;
};

struct oab_control_config {
    enum oab_control_backend backend;
    uint16_t                 sdam_ppid;
    uint8_t                  flag_offset;
    uint8_t                  guard_offset;
    const char              *esp_control_path;
};

struct oab_entry {
    const char           *id;
    const char           *title;
    enum oab_entry_type   type;
    enum oab_entry_role   role;
    bool                  enabled;
    const char           *path;
    const char           *initrd;
    const char           *dtb;
    const char           *adt;
    const char           *trustcache;
    enum oab_action_kind  action;
    bool                  persistent;
    enum oab_guard_policy guard;
    const char           *rollback_id;
};

struct oab_manifest {
    uint32_t                  version;
    struct oab_boot_config    boot;
    struct oab_control_config control;
    const struct oab_entry   *entries;
    size_t                    entry_count;
};

/* Returns true iff `path` is a safe ESP-relative path without traversal (`..`) or drive letters. */
bool oab_path_is_safe(const char *path);

/* Returns true iff `entry` enrolls in the Pre-OS Anti-Bootloop Health Guard (Spec 02 §5.1). */
bool oab_entry_is_guarded(const struct oab_entry *entry);

/* Validate Spec 01 §4.4 semantic invariants on a parsed manifest structure. */
enum oab_manifest_error oab_manifest_validate(const struct oab_manifest *manifest);

/* Static string label helpers (never return NULL). */
const char *oab_target_name(int target);
const char *oab_guard_action_name(int action);
const char *oab_backend_name(enum oab_control_backend backend);

#ifdef __cplusplus
}
#endif

#endif /* OPENARMBOOT_MANIFEST_H */
