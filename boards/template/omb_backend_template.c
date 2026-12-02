/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Board BSP Template — annotated OMB_BACKEND_OPS skeleton.
 *
 * Copy this file into your board directory (e.g. boards/<myboard>/), rename,
 * and replace every TODO stub with real hardware calls. The file compiles
 * standalone with:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
 *      -Iedk2/OpenMultiBootPkg/Library/OpenMultiBootPickerLib \
 *      -c boards/template/omb_backend_template.c
 *
 * Minimal REQUIRED non-NULL hook set (verified against the picker state
 * machine in OpenMultiBootPickerLib.c):
 *
 *   OMBCv1 flavor  : control_read + control_write_verified + launch
 *                    + at least one of reboot / power_off.
 *   SDAM v2 flavor : guard_read + guard_write_verified + launch
 *                    + at least one of reboot / power_off.
 *
 * NULL-hook behaviour of the picker (all safe, but degrade functionality):
 *   - control_read NULL            -> "control unavailable", cell refused,
 *                                     the whole session never writes control.
 *   - control_write_verified NULL  -> every control write fails (-1).
 *   - guard_read NULL              -> SDAM flavour: same refusal path.
 *   - guard_write_verified NULL    -> every SDAM flag/guard write fails (-1).
 *   - battery_mv NULL              -> reported 0 mV = "voltage unknown",
 *                                     guard treats it as NOT low (>= threshold).
 *   - usb_present NULL             -> reported 0 = absent: a tripped guard
 *                                     halts to SHUTDOWN (battery-safe default).
 *   - power_off NULL               -> falls back to reboot; if reboot is also
 *                                     NULL the power action is skipped while
 *                                     the picker still reports the terminal.
 *   - enter_fastboot NULL          -> falls back to reboot.
 *   - launch NULL                  -> every boot "fails" (rc = -1) and the
 *                                     picker arms the fallback chain.
 *   - payload_available NULL       -> the manifest is trusted as-is.
 *   - ui NULL, draw_frame NULL, banner NULL -> safe: no rendering at all.
 */

#include "../../edk2/OpenMultiBootPkg/Include/Library/OpenMultiBootPickerLib.h"

/* Freestanding byte fill (no libc in backend code). */
static void tmpl_zero_local(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t   i;

    for (i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

/* ------------------------------------------------------------------ */
/* OMBCv1 flavor: the 64-byte control block (REQUIRED for ombc-v1).   */
/* ------------------------------------------------------------------ */

static int tmpl_control_read(void *ctx, uint8_t raw[OMBC_V1_SIZE])
{
    (void)ctx;
    /* TODO(board): read the 64-byte OMBCv1 raw buffer from your control
     * storage (UEFI NVRAM variable, ESP file, pstore, ...). Pass the raw
     * bytes through UNMODIFIED: the picker performs ombc_v1_unpack and the
     * strict corrupt-cell refusal itself. Return 0 on success, <0 on I/O
     * error (the picker then refuses the cell and never writes it). */
    tmpl_zero_local(raw, OMBC_V1_SIZE); /* stub: clean all-zero baseline */
    return 0;
}

static int tmpl_control_write_verified(void *ctx, const uint8_t raw[OMBC_V1_SIZE])
{
    (void)ctx;
    /* TODO(board): write the 64-byte block, then READ IT BACK and compare
     * byte-for-byte before returning 0. Any mismatch MUST return <0: the
     * picker never launches without a verified control/guard commit. */
    (void)raw;
    return 0; /* stub: pretend the verified write succeeded */
}

/* ------------------------------------------------------------------ */
/* SDAM v2 flavor: flag byte (0x49) + guard byte (0x4A).               */
/* ------------------------------------------------------------------ */

static int tmpl_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte)
{
    (void)ctx;
    /* TODO(board): read the two SDAM cells. Return 0 on success, <0 on I/O
     * error (refusal path). Ownership/foreign-value checks are done by the
     * picker through the public codecs; just pass bytes through. */
    (void)flag_byte;
    (void)guard_byte;
    return 0; /* stub */
}

static int tmpl_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte)
{
    (void)ctx;
    /* TODO(board): write both cells and read back both values; return <0 on
     * any mismatch. The picker refuses foreign guard bytes before calling
     * this, so a board NEVER needs to re-check ownership here. */
    (void)flag_byte;
    (void)guard_byte;
    return 0; /* stub */
}

/* ------------------------------------------------------------------ */
/* Battery / USB probes for the anti-bootloop guard (optional).        */
/* ------------------------------------------------------------------ */

static unsigned tmpl_battery_mv(void *ctx)
{
    (void)ctx;
    /* TODO(board): return the battery voltage in mV, or 0 when unknown.
     * A value in 1..(threshold-1) (default threshold 3600 mV) forces the
     * guard to halt with SHUTDOWN even when USB is present. */
    return 0u; /* stub: voltage unknown */
}

static int tmpl_usb_present(void *ctx)
{
    (void)ctx;
    /* TODO(board): return 1 when VBUS/charger is detected, 0 otherwise. */
    return 0; /* stub: no USB */
}

/* ------------------------------------------------------------------ */
/* Power actions. At least one of reboot/power_off is REQUIRED so a     */
/* guard halt or the Android one-shot action can complete.             */
/* ------------------------------------------------------------------ */

static void tmpl_power_off(void *ctx)
{
    (void)ctx;
    /* TODO(board): clean shutdown (e.g. EfiResetShutdown / PMIC power-off). */
}

static void tmpl_reboot(void *ctx)
{
    (void)ctx;
    /* TODO(board): cold or warm reset (e.g. EfiResetCold). */
}

static void tmpl_enter_fastboot(void *ctx)
{
    (void)ctx;
    /* TODO(board): OPTIONAL. Reboot into fastboot/recovery with a
     * bootloader reason. NULL falls back to reboot in the picker. */
}

/* ------------------------------------------------------------------ */
/* OS launch (REQUIRED for any functional boot).                        */
/* ------------------------------------------------------------------ */

static int tmpl_launch(void *ctx, const struct omb_entry *entry)
{
    (void)ctx;
    (void)entry;
    /* TODO(board): LoadImage/StartImage the entry->path (EFI stub / XNU
     * loader / chainload), or perform the pre-OS jump. Normally this never
     * returns; return a NEGATIVE value to report a boot failure so the
     * picker arms the rollback -> default -> recovery fallback chain. */
    return -1; /* stub: report "boot failed" so the picker stays testable */
}

/* Optional payload existence probe; NULL = trust the manifest. */
static int tmpl_payload_available(void *ctx, const struct omb_entry *entry)
{
    (void)ctx;
    (void)entry;
    /* TODO(board): OPTIONAL. Return 1 when entry->path exists on disk. */
    return 1; /* stub: trust the manifest */
}

/* ------------------------------------------------------------------ */
/* Optional OMB_UI_OPS: frame rendering + banner. All hooks may be     */
/* NULL (the picker renders nothing); the ui pointer itself may be     */
/* NULL too. Provide a text or GOP renderer here for a visible picker. */
/* ------------------------------------------------------------------ */

static void tmpl_draw_frame(void *ctx, const struct omb_picker_view *view)
{
    (void)ctx;
    /* TODO(board): render view->entries[0..count) with view->focus,
     * view->countdown_active / countdown_left_s and view->full_menu. */
    (void)view;
}

static void tmpl_banner(void *ctx, const char *msg)
{
    (void)ctx;
    /* TODO(board): print the status/error banner line. msg may be NULL. */
    (void)msg;
}

/* ------------------------------------------------------------------ */
/* Wiring: copy-and-fill installs these hooks into the vtables passed  */
/* to omb_picker_init(session, cfg, backend, ui).                      */
/* ------------------------------------------------------------------ */

void board_template_install_backend(struct omb_backend_ops *ops, void *ctx)
{
    if ((ops == 0) || (ctx == 0)) {
        return;
    }
    ops->ctx                    = ctx;
    ops->control_read           = tmpl_control_read;
    ops->control_write_verified = tmpl_control_write_verified;
    ops->guard_read             = tmpl_guard_read;
    ops->guard_write_verified   = tmpl_guard_write_verified;
    ops->battery_mv             = tmpl_battery_mv;
    ops->usb_present            = tmpl_usb_present;
    ops->power_off              = tmpl_power_off;
    ops->reboot                 = tmpl_reboot;
    ops->enter_fastboot         = tmpl_enter_fastboot;
    ops->launch                 = tmpl_launch;
    ops->payload_available      = tmpl_payload_available;
}

void board_template_install_ui(struct omb_ui_ops *ui, void *ctx)
{
    if ((ui == 0) || (ctx == 0)) {
        return;
    }
    ui->ctx        = ctx;
    ui->draw_frame = tmpl_draw_frame;
    ui->banner     = tmpl_banner;
}
