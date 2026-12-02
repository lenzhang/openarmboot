/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot generic Qualcomm SPMI SDAM v2 backend adapter (see
 * omb_sdam_backend.h). Strictly zero-libc in this translation unit: no
 * strcmp/memcpy/memcmp, byte comparisons and transport bookkeeping use the
 * tiny local helpers below. All state lives in caller-owned static
 * storage; no heap, no floating point, no vendor-private constants.
 */

#include "omb_sdam_backend.h"

/* ---- Diagnostics ---- */

static const char *const k_msg_cell_io  = "sdam: cell read failed";
static const char *const k_msg_write_io = "sdam: cell write failed";
static const char *const k_msg_mismatch = "sdam: read-back verify mismatch";
static const char *const k_msg_no_power  = "sdam: power_off hook not installed";
static const char *const k_msg_no_reboot = "sdam: reboot hook not installed";
static const char *const k_msg_no_fbt    = "sdam: enter_fastboot hook not installed";
static const char *const k_msg_no_launch = "sdam: launch hook not installed";

static void sdam_log(struct omb_sdam_ctx *c, const char *msg)
{
    if ((c != 0) && (c->platform != 0) && (c->platform->log != 0)) {
        c->platform->log(c->platform->ctx, msg);
    }
}

/* Validate the instance contract once at the top of every entry point. */
static int sdam_ctx_ok(const struct omb_sdam_ctx *c)
{
    if ((c == 0) || (c->cells == 0) || (c->cells->read_cell == 0) ||
        (c->cells->write_cell == 0))
    {
        return 0;
    }
    /* The flag and guard cells MUST be distinct bytes (Spec 01 invariant). */
    if (c->cells->flag_offset == c->cells->guard_offset) {
        return 0;
    }
    return 1;
}

/* ---- Raw one-byte cell transport with mandatory read-back ---- */

static int sdam_read_cell(struct omb_sdam_ctx *c, unsigned offset, uint8_t *out)
{
    int rc;

    rc = c->cells->read_cell(c->cells->ctx, offset, out);
    c->read_count++;
    if (rc != 0) {
        c->last_error = (unsigned)(-OMB_SDAM_ERR_IO);
        sdam_log(c, k_msg_cell_io);
        return OMB_SDAM_ERR_IO;
    }
    return OMB_SDAM_OK;
}

/* Write one byte, read it back, accept only an exact match. */
static int sdam_write_cell_verified(struct omb_sdam_ctx *c, unsigned offset,
                                    uint8_t value)
{
    uint8_t back = 0u;
    int     rc;

    rc = c->cells->write_cell(c->cells->ctx, offset, value);
    c->write_count++;
    if (rc != 0) {
        c->last_error = (unsigned)(-OMB_SDAM_ERR_IO);
        sdam_log(c, k_msg_write_io);
        return OMB_SDAM_ERR_IO;
    }
    rc = sdam_read_cell(c, offset, &back);
    if (rc != OMB_SDAM_OK) {
        return rc; /* read-back I/O failure already logged */
    }
    if (back != value) {
        c->last_error = (unsigned)(-OMB_SDAM_ERR_VERIFY);
        c->verify_fail_count++;
        sdam_log(c, k_msg_mismatch);
        return OMB_SDAM_ERR_VERIFY;
    }
    c->last_error = 0u;
    return OMB_SDAM_OK;
}

/* ---- OMB_BACKEND_OPS: SDAM v2 control flavor ---- */

int omb_sdam_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;
    uint8_t              flag = 0u;
    uint8_t              guard = 0u;
    int                  rc;

    if ((c == 0) || !sdam_ctx_ok(c) || (flag_byte == 0) || (guard_byte == 0)) {
        return OMB_SDAM_ERR_ARG;
    }
    rc = sdam_read_cell(c, c->cells->flag_offset, &flag);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }
    rc = sdam_read_cell(c, c->cells->guard_offset, &guard);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }
    /* Raw bytes pass through: ownership / foreign checks belong to the
     * public codecs (omb_bootflag_ours, omb_guard_ours). */
    *flag_byte  = flag;
    *guard_byte = guard;
    c->last_error = 0u;
    return OMB_SDAM_OK;
}

int omb_sdam_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;
    int                  rc;

    if ((c == 0) || !sdam_ctx_ok(c)) {
        return OMB_SDAM_ERR_ARG;
    }
    /* Flag first, guard second; a failed flag write aborts before the
     * guard cell is touched so a partial state never lags behind. */
    rc = sdam_write_cell_verified(c, c->cells->flag_offset, flag_byte);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }
    return sdam_write_cell_verified(c, c->cells->guard_offset, guard_byte);
}

/* ---- Sensor wrappers (caller-injected getters; NULL = unknown) ---- */

unsigned omb_sdam_battery_mv(void *ctx)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->battery_mv == 0)) {
        return 0u; /* voltage unknown: guard treats it as not low */
    }
    return c->platform->battery_mv(c->platform->ctx);
}

int omb_sdam_usb_present(void *ctx)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->usb_present == 0)) {
        return 0; /* unknown/absent: tripped guard halts to SHUTDOWN */
    }
    return c->platform->usb_present(c->platform->ctx);
}

/* ---- Power actions: logged stubs delegating to platform hooks ---- */

void omb_sdam_power_off(void *ctx)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->power_off != 0) {
        c->platform->power_off(c->platform->ctx);
        return;
    }
    sdam_log(c, k_msg_no_power);
}

void omb_sdam_reboot(void *ctx)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->reboot != 0) {
        c->platform->reboot(c->platform->ctx);
        return;
    }
    sdam_log(c, k_msg_no_reboot);
}

void omb_sdam_enter_fastboot(void *ctx)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->enter_fastboot != 0) {
        c->platform->enter_fastboot(c->platform->ctx);
        return;
    }
    sdam_log(c, k_msg_no_fbt);
}

int omb_sdam_launch(void *ctx, const struct omb_entry *entry)
{
    struct omb_sdam_ctx *c = (struct omb_sdam_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->launch == 0)) {
        sdam_log(c, k_msg_no_launch);
        return -1; /* report boot failure: picker arms the fallback chain */
    }
    return c->platform->launch(c->platform->ctx, entry);
}

/* ---- Codec-level helper: writer request applied to the flag cell ---- */

int omb_sdam_flag_apply(struct omb_sdam_ctx *ctx, int req, unsigned *new_flag_out)
{
    uint8_t   flag  = 0u;
    uint8_t   guard = 0u;
    unsigned  new_flag = 0u;
    int       rc;

    if ((ctx == 0) || !sdam_ctx_ok(ctx)) {
        return OMB_SDAM_ERR_ARG;
    }
    rc = omb_sdam_guard_read(ctx, &flag, &guard);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }
    /* Public codec refuses foreign flags and reserved Windows requests. */
    if (omb_bootflag_apply((unsigned)flag, req, &new_flag) != 0) {
        ctx->last_error = (unsigned)(-OMB_SDAM_ERR_APPLY);
        return OMB_SDAM_ERR_APPLY; /* foreign / refused: never written */
    }
    if (!omb_guard_ours((unsigned)guard)) {
        ctx->last_error = (unsigned)(-OMB_SDAM_ERR_GUARD_FOREIGN);
        return OMB_SDAM_ERR_GUARD_FOREIGN; /* foreign guard: refuse whole write */
    }
    rc = omb_sdam_guard_write_verified(ctx, (uint8_t)new_flag, guard);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }
    if (new_flag_out != 0) {
        *new_flag_out = new_flag;
    }
    return OMB_SDAM_OK;
}

/* ---- Codec-level helper: one anti-bootloop guard transition ---- */

int omb_sdam_guard_step(struct omb_sdam_ctx *ctx, int has_rollback,
                        struct omb_guard_decision *out)
{
    struct omb_sdam_ctx *c = ctx;
    uint8_t              flag  = 0u;
    uint8_t              guard = 0u;
    unsigned             threshold;
    unsigned             batt_mv;
    unsigned             low_mv;
    int                  usb;
    int                  rc;

    if ((c == 0) || !sdam_ctx_ok(c) || (out == 0)) {
        return OMB_SDAM_ERR_ARG;
    }
    rc = omb_sdam_guard_read(c, &flag, &guard);
    if (rc != OMB_SDAM_OK) {
        return rc;
    }

    threshold = (c->low_batt_threshold_mv > 0u) ? c->low_batt_threshold_mv
                                                : (unsigned)OMB_GUARD_LOW_BATT_MV;
    batt_mv = (c->platform != 0) ? omb_sdam_battery_mv(c) : 0u;
    low_mv  = ((batt_mv > 0u) && (batt_mv < threshold)) ? batt_mv : 0u;
    usb     = (c->platform != 0) ? omb_sdam_usb_present(c) : 0;

    /* Value-initialization from the return slot (sret): no struct-to-struct
     * assignment, hence no implicit libc memcpy in the freestanding object. */
    struct omb_guard_decision d = omb_guard_next_action((unsigned)guard,
                                                        has_rollback, usb,
                                                        low_mv, threshold);
    /* Field-wise copy: never a struct-to-struct assignment. */
    out->action     = d.action;
    out->write_byte = d.write_byte;
    out->next_byte  = d.next_byte;
    out->prev_count = d.prev_count;

    if (d.write_byte && (d.action != OMB_BG_FOREIGN_BYPASS)) {
        /* Commit the guard byte through the guard cell ONLY: the boot flag
         * cell stays untouched during a guard step. */
        rc = sdam_write_cell_verified(c, c->cells->guard_offset,
                                      (uint8_t)d.next_byte);
        if (rc != OMB_SDAM_OK) {
            return rc;
        }
    }
    return OMB_SDAM_OK;
}

/* ---- Static ops template + field-wise installer (no struct memcpy) ---- */

const struct omb_backend_ops omb_sdam_backend_ops_template = {
    .ctx                    = 0,
    .control_read           = 0, /* SDAM flavor: OMBCv1 hooks unused */
    .control_write_verified = 0,
    .guard_read             = omb_sdam_guard_read,
    .guard_write_verified   = omb_sdam_guard_write_verified,
    .battery_mv             = omb_sdam_battery_mv,
    .usb_present            = omb_sdam_usb_present,
    .power_off              = omb_sdam_power_off,
    .reboot                 = omb_sdam_reboot,
    .enter_fastboot         = omb_sdam_enter_fastboot,
    .launch                 = omb_sdam_launch,
    .payload_available      = 0  /* trust the manifest */
};

void omb_sdam_backend_fill_ops(struct omb_backend_ops *ops, struct omb_sdam_ctx *ctx)
{
    if ((ops == 0) || (ctx == 0)) {
        return;
    }
    ops->ctx                    = ctx;
    ops->control_read           = omb_sdam_backend_ops_template.control_read;
    ops->control_write_verified = omb_sdam_backend_ops_template.control_write_verified;
    ops->guard_read             = omb_sdam_backend_ops_template.guard_read;
    ops->guard_write_verified   = omb_sdam_backend_ops_template.guard_write_verified;
    ops->battery_mv             = omb_sdam_backend_ops_template.battery_mv;
    ops->usb_present            = omb_sdam_backend_ops_template.usb_present;
    ops->power_off              = omb_sdam_backend_ops_template.power_off;
    ops->reboot                 = omb_sdam_backend_ops_template.reboot;
    ops->enter_fastboot         = omb_sdam_backend_ops_template.enter_fastboot;
    ops->launch                 = omb_sdam_backend_ops_template.launch;
    ops->payload_available      = omb_sdam_backend_ops_template.payload_available;
}
