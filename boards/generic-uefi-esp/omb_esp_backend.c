/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot portable OMBCv1 ESP-file backend (see omb_esp_backend.h).
 *
 * Strictly zero-libc in this translation unit: the tiny local byte helpers
 * below replace strcmp/memcpy/memcmp, so the object links into UEFI DXE/BDS
 * firmware and host tests alike without pulling in the C library. All state
 * lives in caller-owned static storage; no heap, no floating point.
 */

#include "omb_esp_backend.h"

/* ---- Freestanding local byte helpers (zero libc) ---- */

static void esp_zero_local(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t   i;

    for (i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void esp_copy_local(void *dst, const void *src, size_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    uint8_t       *d = (uint8_t *)dst;
    size_t         i;

    for (i = 0u; i < len; i++) {
        d[i] = s[i];
    }
}

/* Returns 1 iff the two buffers match byte-for-byte. */
static int esp_cmp_local(const void *a, const void *b, size_t len)
{
    const uint8_t *x = (const uint8_t *)a;
    const uint8_t *y = (const uint8_t *)b;
    size_t         i;

    for (i = 0u; i < len; i++) {
        if (x[i] != y[i]) {
            return 0;
        }
    }
    return 1;
}

/* ---- Diagnostics ---- */

static const char *const k_msg_write_io   = "esp: block write failed";
static const char *const k_msg_readback   = "esp: read-back I/O failed";
static const char *const k_msg_mismatch   = "esp: read-back verify mismatch";
static const char *const k_msg_no_power   = "esp: power_off hook not installed";
static const char *const k_msg_no_reboot  = "esp: reboot hook not installed";
static const char *const k_msg_no_fbt     = "esp: enter_fastboot hook not installed";
static const char *const k_msg_no_launch  = "esp: launch hook not installed";

static void esp_log(struct omb_esp_ctx *c, const char *msg)
{
    if ((c != 0) && (c->platform != 0) && (c->platform->log != 0)) {
        c->platform->log(c->platform->ctx, msg);
    }
}

/* ---- Control block I/O (raw pass-through; the picker does unpack) ---- */

int omb_esp_control_read(void *ctx, uint8_t raw[OMBC_V1_SIZE])
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;
    uint8_t             blk[OMB_ESP_BLOCK_SIZE];
    size_t              i;
    int                 rc;

    if ((c == 0) || (c->io == 0) || (c->io->read_blocks == 0) || (raw == 0)) {
        return OMB_ESP_ERR_ARG;
    }
    rc = c->io->read_blocks(c->io->ctx, c->io->control_lba, blk, 1u);
    c->read_count++;
    if (rc != 0) {
        c->last_error = (unsigned)(-OMB_ESP_ERR_IO);
        return OMB_ESP_ERR_IO;
    }
    /* Fixed-offset read of the 64-byte wire buffer at the start of the
     * control block. Raw bytes pass through unmodified: ombc_v1_unpack and
     * the strict corrupt-cell refusal are the picker's job. */
    for (i = 0u; i < OMBC_V1_SIZE; i++) {
        raw[i] = blk[i];
    }
    c->last_error = 0u;
    return OMB_ESP_OK;
}

int omb_esp_control_write_verified(void *ctx, const uint8_t raw[OMBC_V1_SIZE])
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;
    uint8_t             blk[OMB_ESP_BLOCK_SIZE];
    int                 rc;

    if ((c == 0) || (c->io == 0) || (c->io->write_blocks == 0) ||
        (c->io->read_blocks == 0) || (raw == 0))
    {
        return OMB_ESP_ERR_ARG;
    }

    /* Fixed region layout: control block at the start of the block, the
     * remainder of the dedicated block is zero padding. */
    esp_zero_local(blk, sizeof(blk));
    esp_copy_local(blk, raw, OMBC_V1_SIZE);

    rc = c->io->write_blocks(c->io->ctx, c->io->control_lba, blk, 1u);
    c->write_count++;
    if (rc != 0) {
        c->last_error = (unsigned)(-OMB_ESP_ERR_IO);
        esp_log(c, k_msg_write_io);
        return OMB_ESP_ERR_IO;
    }

    /* Mandatory read-back verification (Spec 05 safe-write protocol). */
    rc = c->io->read_blocks(c->io->ctx, c->io->control_lba, blk, 1u);
    c->read_count++;
    if (rc != 0) {
        c->last_error = (unsigned)(-OMB_ESP_ERR_IO);
        esp_log(c, k_msg_readback);
        return OMB_ESP_ERR_IO;
    }
    if (!esp_cmp_local(blk, raw, OMBC_V1_SIZE)) {
        c->last_error = (unsigned)(-OMB_ESP_ERR_VERIFY);
        c->verify_fail_count++;
        esp_log(c, k_msg_mismatch);
        return OMB_ESP_ERR_VERIFY;
    }
    c->last_error = 0u;
    return OMB_ESP_OK;
}

/* ---- Sensor wrappers (caller-injected getters; NULL = unknown) ---- */

unsigned omb_esp_battery_mv(void *ctx)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->battery_mv == 0)) {
        return 0u; /* voltage unknown: guard treats it as not low */
    }
    return c->platform->battery_mv(c->platform->ctx);
}

int omb_esp_usb_present(void *ctx)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->usb_present == 0)) {
        return 0; /* unknown/absent: tripped guard halts to SHUTDOWN */
    }
    return c->platform->usb_present(c->platform->ctx);
}

/* ---- Power actions: logged stubs delegating to platform hooks ---- */

void omb_esp_power_off(void *ctx)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->power_off != 0) {
        c->platform->power_off(c->platform->ctx);
        return;
    }
    esp_log(c, k_msg_no_power);
}

void omb_esp_reboot(void *ctx)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->reboot != 0) {
        c->platform->reboot(c->platform->ctx);
        return;
    }
    esp_log(c, k_msg_no_reboot);
}

void omb_esp_enter_fastboot(void *ctx)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0)) {
        return;
    }
    if (c->platform->enter_fastboot != 0) {
        c->platform->enter_fastboot(c->platform->ctx);
        return;
    }
    esp_log(c, k_msg_no_fbt);
}

int omb_esp_launch(void *ctx, const struct omb_entry *entry)
{
    struct omb_esp_ctx *c = (struct omb_esp_ctx *)ctx;

    if ((c == 0) || (c->platform == 0) || (c->platform->launch == 0)) {
        esp_log(c, k_msg_no_launch);
        return -1; /* report boot failure: picker arms the fallback chain */
    }
    return c->platform->launch(c->platform->ctx, entry);
}

/* ---- Static ops template + field-wise installer (no struct memcpy) ---- */

const struct omb_backend_ops omb_esp_backend_ops_template = {
    .ctx                    = 0,
    .control_read           = omb_esp_control_read,
    .control_write_verified = omb_esp_control_write_verified,
    .guard_read             = 0, /* ESP flavor: SDAM hooks unused */
    .guard_write_verified   = 0,
    .battery_mv             = omb_esp_battery_mv,
    .usb_present            = omb_esp_usb_present,
    .power_off              = omb_esp_power_off,
    .reboot                 = omb_esp_reboot,
    .enter_fastboot         = omb_esp_enter_fastboot,
    .launch                 = omb_esp_launch,
    .payload_available      = 0  /* trust the manifest */
};

void omb_esp_backend_fill_ops(struct omb_backend_ops *ops, struct omb_esp_ctx *ctx)
{
    if ((ops == 0) || (ctx == 0)) {
        return;
    }
    ops->ctx                    = ctx;
    ops->control_read           = omb_esp_backend_ops_template.control_read;
    ops->control_write_verified = omb_esp_backend_ops_template.control_write_verified;
    ops->guard_read             = omb_esp_backend_ops_template.guard_read;
    ops->guard_write_verified   = omb_esp_backend_ops_template.guard_write_verified;
    ops->battery_mv             = omb_esp_backend_ops_template.battery_mv;
    ops->usb_present            = omb_esp_backend_ops_template.usb_present;
    ops->power_off              = omb_esp_backend_ops_template.power_off;
    ops->reboot                 = omb_esp_backend_ops_template.reboot;
    ops->enter_fastboot         = omb_esp_backend_ops_template.enter_fastboot;
    ops->launch                 = omb_esp_backend_ops_template.launch;
    ops->payload_available      = omb_esp_backend_ops_template.payload_available;
}
