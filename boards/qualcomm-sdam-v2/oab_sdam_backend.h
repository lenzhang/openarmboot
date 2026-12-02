/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot generic Qualcomm SPMI SDAM v2 backend adapter (Spec 02
 * Profile A): 1-byte boot flag + 1-byte anti-bootloop guard inside a PMIC
 * SDAM, strictly wrapping the public `bootflag.h` / `bootguard.h` codecs.
 *
 * Deliberately vendor-neutral: the ONLY hardware constants are the two
 * documented cell offsets (default 0x49 flag / 0x4A guard, public
 * OAB_BOOTFLAG_DEFAULT_PPID). Raw cell transport is injected through
 * `struct oab_sdam_cell_ops`, so the same .c compiles for ABL/UEFI
 * firmware and host unit tests with zero libc, zero heap.
 */
#ifndef BOARDS_QUALCOMM_SDAM_V2_OAB_SDAM_BACKEND_H
#define BOARDS_QUALCOMM_SDAM_V2_OAB_SDAM_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#include "../../edk2/OpenArmBootPkg/Include/Library/OpenArmBootPickerLib.h"

/* Backend status codes (all failures are negative; picker treats <0 as I/O). */
#define OAB_SDAM_OK               0
#define OAB_SDAM_ERR_ARG          -1
#define OAB_SDAM_ERR_IO           -2
#define OAB_SDAM_ERR_VERIFY       -3 /* cell write completed but read-back mismatch */
#define OAB_SDAM_ERR_APPLY        -4 /* codec refused the request (foreign byte) */
#define OAB_SDAM_ERR_GUARD_FOREIGN -5 /* foreign guard byte: whole write refused */

/*
 * Caller-injected raw cell transport (one byte per call, SPMI/PMIC-side).
 * `read_cell` reads the byte at the SDAM byte offset; `write_cell` writes
 * one byte (unverified: the backend performs the mandatory read-back).
 * Both return 0 on success, <0 on failure.
 */
struct oab_sdam_cell_ops {
    void *ctx;
    int (*read_cell)(void *ctx, unsigned offset, uint8_t *out);
    int (*write_cell)(void *ctx, unsigned offset, uint8_t value);
    unsigned flag_offset;   /* default OAB_BOOTFLAG_DEFAULT_OFFSET (0x49) */
    unsigned guard_offset;  /* default OAB_GUARD_DEFAULT_OFFSET    (0x4A) */
};

/*
 * Caller-injected platform hooks. Every field may be NULL:
 *   battery_mv NULL    -> 0 mV (unknown; guard treats it as not low)
 *   usb_present NULL   -> 0 (absent; tripped guard halts to SHUTDOWN)
 *   power_off NULL     -> picker falls back to reboot (or skips the action)
 *   reboot NULL        -> reset action skipped by the picker
 *   launch NULL        -> backend reports boot failure (-1) with a log line
 *   log NULL           -> diagnostics silently dropped
 */
struct oab_sdam_platform_ops {
    void *ctx;
    unsigned (*battery_mv)(void *ctx);
    int (*usb_present)(void *ctx);
    void (*power_off)(void *ctx);
    void (*reboot)(void *ctx);
    void (*enter_fastboot)(void *ctx);
    int (*launch)(void *ctx, const struct oab_entry *entry);
    void (*log)(void *ctx, const char *msg);
};

/* Backend instance context (allocate statically; never move after init). */
struct oab_sdam_ctx {
    const struct oab_sdam_cell_ops    *cells;    /* raw one-byte transport */
    const struct oab_sdam_platform_ops *platform; /* power/launch/sensors  */
    unsigned low_batt_threshold_mv;    /* 0 -> OAB_GUARD_LOW_BATT_MV       */
    unsigned last_error;               /* last failure code                */
    unsigned read_count;               /* diagnostics                      */
    unsigned write_count;              /* diagnostics                      */
    unsigned verify_fail_count;        /* diagnostics                      */
};

/* ---- OAB_BACKEND_OPS hooks (SDAM v2 flavor core) ---- */
int      oab_sdam_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte);
int      oab_sdam_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte);
unsigned oab_sdam_battery_mv(void *ctx);
int      oab_sdam_usb_present(void *ctx);
void     oab_sdam_power_off(void *ctx);
void     oab_sdam_reboot(void *ctx);
void     oab_sdam_enter_fastboot(void *ctx);
int      oab_sdam_launch(void *ctx, const struct oab_entry *entry);

/* Static, zero-libc ops template (ctx NULL; fill before use). */
extern const struct oab_backend_ops oab_sdam_backend_ops_template;

/* Copy the template into `ops` field-by-field and bind `ctx`. The ctx and
 * the cells/platform structs it points to MUST NOT move after init. */
void oab_sdam_backend_fill_ops(struct oab_backend_ops *ops, struct oab_sdam_ctx *ctx);

/*
 * ---- Codec-level helpers (pre-OS selectors / maintenance tools) ----
 * These wrap the public codecs so a pre-OS environment can operate the
 * cells without linking the picker state machine.
 *
 * oab_sdam_flag_apply: read the flag cell, apply writer request `req`
 * (enum oab_bootflag_req) via oab_bootflag_apply, then verified-write
 * (new_flag, current_guard). Returns:
 *   0  success, *new_flag_out carries the committed byte
 *   OAB_SDAM_ERR_APPLY        old flag foreign / req refused (never written)
 *   OAB_SDAM_ERR_GUARD_FOREIGN guard byte foreign: whole write refused
 *   OAB_SDAM_ERR_IO / OAB_SDAM_ERR_VERIFY / OAB_SDAM_ERR_ARG  transport errors
 */
int oab_sdam_flag_apply(struct oab_sdam_ctx *ctx, int req, unsigned *new_flag_out);

/*
 * oab_sdam_guard_step: evaluate one anti-bootloop transition with
 * oab_guard_next_action using the ctx battery/usb sensors, then commit the
 * resulting guard byte through the guard cell ONLY (the flag cell is left
 * untouched). A foreign guard byte bypasses without any write. Returns 0
 * when the decision was evaluated (commit performed if requested), <0 on
 * transport failure. `out` receives the full decision.
 */
int oab_sdam_guard_step(struct oab_sdam_ctx *ctx, int has_rollback,
                        struct oab_guard_decision *out);

#endif /* BOARDS_QUALCOMM_SDAM_V2_OAB_SDAM_BACKEND_H */
