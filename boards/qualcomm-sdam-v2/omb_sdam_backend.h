/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot generic Qualcomm SPMI SDAM v2 backend adapter (Spec 02
 * Profile A): 1-byte boot flag + 1-byte anti-bootloop guard inside a PMIC
 * SDAM, strictly wrapping the public `bootflag.h` / `bootguard.h` codecs.
 *
 * Deliberately vendor-neutral: the ONLY hardware constants are the two
 * documented cell offsets (default 0x49 flag / 0x4A guard, public
 * OMB_BOOTFLAG_DEFAULT_PPID). Raw cell transport is injected through
 * `struct omb_sdam_cell_ops`, so the same .c compiles for ABL/UEFI
 * firmware and host unit tests with zero libc, zero heap.
 */
#ifndef BOARDS_QUALCOMM_SDAM_V2_OMB_SDAM_BACKEND_H
#define BOARDS_QUALCOMM_SDAM_V2_OMB_SDAM_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#include "../../edk2/OpenMultiBootPkg/Include/Library/OpenMultiBootPickerLib.h"

/* Backend status codes (all failures are negative; picker treats <0 as I/O). */
#define OMB_SDAM_OK               0
#define OMB_SDAM_ERR_ARG          -1
#define OMB_SDAM_ERR_IO           -2
#define OMB_SDAM_ERR_VERIFY       -3 /* cell write completed but read-back mismatch */
#define OMB_SDAM_ERR_APPLY        -4 /* codec refused the request (foreign byte) */
#define OMB_SDAM_ERR_GUARD_FOREIGN -5 /* foreign guard byte: whole write refused */

/*
 * Caller-injected raw cell transport (one byte per call, SPMI/PMIC-side).
 * `read_cell` reads the byte at the SDAM byte offset; `write_cell` writes
 * one byte (unverified: the backend performs the mandatory read-back).
 * Both return 0 on success, <0 on failure.
 */
struct omb_sdam_cell_ops {
    void *ctx;
    int (*read_cell)(void *ctx, unsigned offset, uint8_t *out);
    int (*write_cell)(void *ctx, unsigned offset, uint8_t value);
    unsigned flag_offset;   /* default OMB_BOOTFLAG_DEFAULT_OFFSET (0x49) */
    unsigned guard_offset;  /* default OMB_GUARD_DEFAULT_OFFSET    (0x4A) */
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
struct omb_sdam_platform_ops {
    void *ctx;
    unsigned (*battery_mv)(void *ctx);
    int (*usb_present)(void *ctx);
    void (*power_off)(void *ctx);
    void (*reboot)(void *ctx);
    void (*enter_fastboot)(void *ctx);
    int (*launch)(void *ctx, const struct omb_entry *entry);
    void (*log)(void *ctx, const char *msg);
};

/* Backend instance context (allocate statically; never move after init). */
struct omb_sdam_ctx {
    const struct omb_sdam_cell_ops    *cells;    /* raw one-byte transport */
    const struct omb_sdam_platform_ops *platform; /* power/launch/sensors  */
    unsigned low_batt_threshold_mv;    /* 0 -> OMB_GUARD_LOW_BATT_MV       */
    unsigned last_error;               /* last failure code                */
    unsigned read_count;               /* diagnostics                      */
    unsigned write_count;              /* diagnostics                      */
    unsigned verify_fail_count;        /* diagnostics                      */
};

/* ---- OMB_BACKEND_OPS hooks (SDAM v2 flavor core) ---- */
int      omb_sdam_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte);
int      omb_sdam_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte);
unsigned omb_sdam_battery_mv(void *ctx);
int      omb_sdam_usb_present(void *ctx);
void     omb_sdam_power_off(void *ctx);
void     omb_sdam_reboot(void *ctx);
void     omb_sdam_enter_fastboot(void *ctx);
int      omb_sdam_launch(void *ctx, const struct omb_entry *entry);

/* Static, zero-libc ops template (ctx NULL; fill before use). */
extern const struct omb_backend_ops omb_sdam_backend_ops_template;

/* Copy the template into `ops` field-by-field and bind `ctx`. The ctx and
 * the cells/platform structs it points to MUST NOT move after init. */
void omb_sdam_backend_fill_ops(struct omb_backend_ops *ops, struct omb_sdam_ctx *ctx);

/*
 * ---- Codec-level helpers (pre-OS selectors / maintenance tools) ----
 * These wrap the public codecs so a pre-OS environment can operate the
 * cells without linking the picker state machine.
 *
 * omb_sdam_flag_apply: read the flag cell, apply writer request `req`
 * (enum omb_bootflag_req) via omb_bootflag_apply, then verified-write
 * (new_flag, current_guard). Returns:
 *   0  success, *new_flag_out carries the committed byte
 *   OMB_SDAM_ERR_APPLY        old flag foreign / req refused (never written)
 *   OMB_SDAM_ERR_GUARD_FOREIGN guard byte foreign: whole write refused
 *   OMB_SDAM_ERR_IO / OMB_SDAM_ERR_VERIFY / OMB_SDAM_ERR_ARG  transport errors
 */
int omb_sdam_flag_apply(struct omb_sdam_ctx *ctx, int req, unsigned *new_flag_out);

/*
 * omb_sdam_guard_step: evaluate one anti-bootloop transition with
 * omb_guard_next_action using the ctx battery/usb sensors, then commit the
 * resulting guard byte through the guard cell ONLY (the flag cell is left
 * untouched). A foreign guard byte bypasses without any write. Returns 0
 * when the decision was evaluated (commit performed if requested), <0 on
 * transport failure. `out` receives the full decision.
 */
int omb_sdam_guard_step(struct omb_sdam_ctx *ctx, int has_rollback,
                        struct omb_guard_decision *out);

#endif /* BOARDS_QUALCOMM_SDAM_V2_OMB_SDAM_BACKEND_H */
