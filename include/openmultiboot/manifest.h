/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Spec 01 — Declarative Manifest & Policy Types (C11 Freestanding).
 *
 * Mirrors `schema/multiboot.v1.schema.json` and Spec 01 §4 semantic invariants.
 * Pure freestanding C11, zero heap allocation, zero libc dependency.
 */
#ifndef OPENMULTIBOOT_MANIFEST_H
#define OPENMULTIBOOT_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMB_MANIFEST_VERSION        1u
#define OMB_MANIFEST_MAX_BYTES      65536u
#define OMB_MANIFEST_MAX_ENTRIES    64u
#define OMB_ID_MAX_LEN              64u
#define OMB_TITLE_MAX_LEN           128u
#define OMB_PATH_MAX_LEN            256u
#define OMB_DEFAULT_GUARD_TIMEOUT_S 180u
#define OMB_MIN_GUARD_TIMEOUT_S     60u
#define OMB_DEFAULT_GUARD_MAX_FAILS 2u
#define OMB_DEFAULT_LOW_BATT_MV     3600u

enum omb_arch {
    OMB_ARCH_UNKNOWN = 0,
    OMB_ARCH_AARCH64 = 1,
    OMB_ARCH_X86_64  = 2,
    OMB_ARCH_RISCV64 = 3
};

enum omb_picker_mode {
    OMB_PICKER_GRAPHICAL = 0,
    OMB_PICKER_TEXT      = 1,
    OMB_PICKER_SILENT    = 2
};

enum omb_control_backend {
    OMB_BACKEND_UEFI_NVRAM = 0,
    OMB_BACKEND_SDAM_V2    = 1,
    OMB_BACKEND_PSTORE     = 2,
    OMB_BACKEND_ESP_FILE   = 3
};

enum omb_entry_type {
    OMB_ENTRY_XNU     = 0,
    OMB_ENTRY_LINUX   = 1,
    OMB_ENTRY_EFI     = 2,
    OMB_ENTRY_WINDOWS = 3,
    OMB_ENTRY_ANDROID = 4,
    OMB_ENTRY_ACTION  = 5
};

enum omb_entry_role {
    OMB_ROLE_PRIMARY     = 0,
    OMB_ROLE_ROLLBACK    = 1,
    OMB_ROLE_DIAGNOSTIC  = 2,
    OMB_ROLE_MAINTENANCE = 3,
    OMB_ROLE_TOOL        = 4
};

enum omb_action_kind {
    OMB_ACTION_NONE     = 0,
    OMB_ACTION_ANDROID  = 1,
    OMB_ACTION_TOOLS    = 2,
    OMB_ACTION_SHUTDOWN = 3,
    OMB_ACTION_RESET    = 4,
    OMB_ACTION_FASTBOOT = 5
};

enum omb_guard_policy {
    OMB_GUARD_AUTO   = 0,
    OMB_GUARD_ALWAYS = 1,
    OMB_GUARD_NEVER  = 2
};

/* Manifest validation error codes (0 = valid). */
enum omb_manifest_error {
    OMB_MERR_OK                   = 0,
    OMB_MERR_BAD_VERSION          = 1,
    OMB_MERR_NO_ENTRIES           = 2,
    OMB_MERR_DUPLICATE_ID         = 3,
    OMB_MERR_DEFAULT_NOT_FOUND    = 4,
    OMB_MERR_DEFAULT_DISABLED     = 5,
    OMB_MERR_DEFAULT_IS_ROLLBACK  = 6,
    OMB_MERR_BAD_GUARD_TIMEOUT    = 7,
    OMB_MERR_SDAM_OFFSET_COLLIDE  = 8,
    OMB_MERR_UNSAFE_PATH          = 9,
    OMB_MERR_WINDOWS_GUARD_ALWAYS = 10,
    OMB_MERR_NONPERSIST_GUARD     = 11,
    OMB_MERR_BAD_ROLLBACK_REF     = 12,
    OMB_MERR_MISSING_PATH         = 13,
    OMB_MERR_MISSING_ACTION       = 14
};

struct omb_boot_config {
    const char          *default_id;
    int32_t              timeout_sec;
    enum omb_picker_mode picker_mode;
    bool                 auto_detect_windows;
    uint32_t             guard_timeout_sec;
    uint8_t              guard_max_fails;
    uint16_t             low_battery_mv;
};

struct omb_control_config {
    enum omb_control_backend backend;
    uint16_t                 sdam_ppid;
    uint8_t                  flag_offset;
    uint8_t                  guard_offset;
    const char              *esp_control_path;
};

struct omb_entry {
    const char           *id;
    const char           *title;
    enum omb_entry_type   type;
    enum omb_entry_role   role;
    bool                  enabled;
    const char           *path;
    const char           *initrd;
    const char           *dtb;
    const char           *adt;
    const char           *trustcache;
    enum omb_action_kind  action;
    bool                  persistent;
    enum omb_guard_policy guard;
    const char           *rollback_id;
};

struct omb_manifest {
    uint32_t                  version;
    struct omb_boot_config    boot;
    struct omb_control_config control;
    const struct omb_entry   *entries;
    size_t                    entry_count;
};

/* Returns true iff `path` is a safe ESP-relative path without traversal (`..`) or drive letters. */
bool omb_path_is_safe(const char *path);

/* Returns true iff `entry` enrolls in the Pre-OS Anti-Bootloop Health Guard (Spec 02 §5.1). */
bool omb_entry_is_guarded(const struct omb_entry *entry);

/* Validate Spec 01 §4.4 semantic invariants on a parsed manifest structure. */
enum omb_manifest_error omb_manifest_validate(const struct omb_manifest *manifest);

/* Static string label helpers (never return NULL). */
const char *omb_target_name(int target);
const char *omb_guard_action_name(int action);
const char *omb_backend_name(enum omb_control_backend backend);

#ifdef __cplusplus
}
#endif

#endif /* OPENMULTIBOOT_MANIFEST_H */
