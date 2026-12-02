/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Core Freestanding C11 Library (`libopenarmboot.a`).
 *
 * Strictly freestanding: zero libc calls, zero heap allocation, zero FP/SIMD.
 * Implements OABCv1 64-byte Control Block + IEEE CRC-32, manifest invariant
 * validator, and human-readable protocol name helpers.
 */

#include "openarmboot/bootflag.h"
#include "openarmboot/bootguard.h"
#include "openarmboot/manifest.h"
#include "openarmboot/oabc_v1.h"

/* ---- Freestanding internal byte/string helpers ---- */

static size_t oab_strnlen_local(const char *s, size_t max_len)
{
    size_t n = 0u;
    if (s == 0) {
        return 0u;
    }
    while ((n < max_len) && (s[n] != '\0')) {
        n++;
    }
    return n;
}

static int oab_streq_local(const char *a, const char *b)
{
    size_t i = 0u;
    if ((a == 0) || (b == 0)) {
        return 0;
    }
    while ((a[i] != '\0') && (b[i] != '\0')) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == b[i];
}

static void oab_zero_local(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void oab_put_le16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void oab_put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t oab_get_le16(const uint8_t *src)
{
    return (uint16_t)(((uint16_t)src[0]) | ((uint16_t)src[1] << 8));
}

static uint32_t oab_get_le32(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

/* ---- Spec 02 Profile B: OABCv1 64-byte Control Block ---- */

static const uint8_t OABC_V1_MAGIC_BYTES[8] = {
    'O', 'A', 'B', 'C', 'v', '1', 0x00u, 0x00u
};

uint32_t oabc_crc32_ieee(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    unsigned bit;

    if ((data == 0) && (len > 0u)) {
        return 0u;
    }
    for (i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (bit = 0u; bit < 8u; bit++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

void oabc_v1_init(struct oabc_v1_block *blk)
{
    if (blk == 0) {
        return;
    }
    oab_zero_local(blk, sizeof(*blk));
    blk->version         = OABC_V1_VERSION;
    blk->guard_max_fails = OAB_GUARD_MAX_FAILS;
}

int oabc_v1_pack(const struct oabc_v1_block *blk, uint8_t out[OABC_V1_SIZE])
{
    size_t i;
    size_t once_len;
    size_t def_len;
    uint32_t crc;

    if ((blk == 0) || (out == 0)) {
        return OABC_ERR_ARG;
    }

    once_len = oab_strnlen_local(blk->once_id, OABC_V1_ID_MAX_BYTES + 1u);
    def_len  = oab_strnlen_local(blk->default_id, OABC_V1_ID_MAX_BYTES + 1u);
    if ((once_len > OABC_V1_ID_MAX_BYTES) || (def_len > OABC_V1_ID_MAX_BYTES)) {
        return OABC_ERR_ID_LEN;
    }

    oab_zero_local(out, OABC_V1_SIZE);
    for (i = 0u; i < 8u; i++) {
        out[i] = OABC_V1_MAGIC_BYTES[i];
    }
    oab_put_le16(out + 8u, blk->version);
    oab_put_le16(out + 10u, blk->flags);
    oab_put_le32(out + 12u, blk->generation);
    out[16u] = blk->guard_fail_count;
    out[17u] = blk->guard_max_fails;
    oab_put_le16(out + 18u, 0u);
    for (i = 0u; i < once_len; i++) {
        out[20u + i] = (uint8_t)blk->once_id[i];
    }
    for (i = 0u; i < def_len; i++) {
        out[36u + i] = (uint8_t)blk->default_id[i];
    }
    oab_put_le64(out + 52u, blk->last_error_code);

    crc = oabc_crc32_ieee(out, OABC_V1_CRC_OFFSET);
    oab_put_le32(out + OABC_V1_CRC_OFFSET, crc);
    return OABC_OK;
}

int oabc_v1_unpack(const uint8_t raw[OABC_V1_SIZE], struct oabc_v1_block *blk)
{
    size_t i;
    uint8_t any_nonzero = 0u;
    uint16_t version;
    uint32_t stored_crc;
    uint32_t calc_crc;

    if ((raw == 0) || (blk == 0)) {
        return OABC_ERR_ARG;
    }

    for (i = 0u; i < OABC_V1_SIZE; i++) {
        any_nonzero |= raw[i];
    }
    if (any_nonzero == 0u) {
        oabc_v1_init(blk);
        return OABC_OK;
    }

    for (i = 0u; i < 8u; i++) {
        if (raw[i] != OABC_V1_MAGIC_BYTES[i]) {
            return OABC_ERR_MAGIC;
        }
    }

    version = oab_get_le16(raw + 8u);
    if (version != OABC_V1_VERSION) {
        return OABC_ERR_VERSION;
    }

    stored_crc = oab_get_le32(raw + OABC_V1_CRC_OFFSET);
    calc_crc   = oabc_crc32_ieee(raw, OABC_V1_CRC_OFFSET);
    if (stored_crc != calc_crc) {
        return OABC_ERR_CRC;
    }

    oab_zero_local(blk, sizeof(*blk));
    blk->version          = version;
    blk->flags            = oab_get_le16(raw + 10u);
    blk->generation       = oab_get_le32(raw + 12u);
    blk->guard_fail_count = raw[16u];
    blk->guard_max_fails  = raw[17u];
    for (i = 0u; i < OABC_V1_ID_MAX_BYTES; i++) {
        if (raw[20u + i] == 0u) {
            break;
        }
        blk->once_id[i] = (char)raw[20u + i];
    }
    blk->once_id[OABC_V1_ID_MAX_BYTES] = '\0';
    for (i = 0u; i < OABC_V1_ID_MAX_BYTES; i++) {
        if (raw[36u + i] == 0u) {
            break;
        }
        blk->default_id[i] = (char)raw[36u + i];
    }
    blk->default_id[OABC_V1_ID_MAX_BYTES] = '\0';
    blk->last_error_code = oab_get_le64(raw + 52u);
    return OABC_OK;
}

int oabc_v1_consume_once(
    struct oabc_v1_block *blk,
    char target_out[OABC_V1_ID_MAX_BYTES + 1u],
    int *mutated)
{
    size_t i;
    if ((blk == 0) || (target_out == 0) || (mutated == 0)) {
        return OABC_ERR_ARG;
    }
    oab_zero_local(target_out, OABC_V1_ID_MAX_BYTES + 1u);

    if (blk->once_id[0] != '\0') {
        for (i = 0u; (i < OABC_V1_ID_MAX_BYTES) && (blk->once_id[i] != '\0'); i++) {
            target_out[i] = blk->once_id[i];
        }
        oab_zero_local(blk->once_id, sizeof(blk->once_id));
        blk->generation += 1u;
        *mutated = 1;
        return OABC_OK;
    }

    for (i = 0u; (i < OABC_V1_ID_MAX_BYTES) && (blk->default_id[i] != '\0'); i++) {
        target_out[i] = blk->default_id[i];
    }
    *mutated = 0;
    return OABC_OK;
}

static int oabc_copy_id(char dst[OABC_V1_ID_MAX_BYTES + 1u], const char *id)
{
    size_t len;
    size_t i;

    if (id == 0) {
        oab_zero_local(dst, OABC_V1_ID_MAX_BYTES + 1u);
        return OABC_OK;
    }
    len = oab_strnlen_local(id, OABC_V1_ID_MAX_BYTES + 1u);
    if (len > OABC_V1_ID_MAX_BYTES) {
        return OABC_ERR_ID_LEN;
    }
    oab_zero_local(dst, OABC_V1_ID_MAX_BYTES + 1u);
    for (i = 0u; i < len; i++) {
        dst[i] = id[i];
    }
    return OABC_OK;
}

int oabc_v1_set_once(struct oabc_v1_block *blk, const char *id)
{
    int rc;
    if (blk == 0) {
        return OABC_ERR_ARG;
    }
    rc = oabc_copy_id(blk->once_id, id);
    if (rc != OABC_OK) {
        return rc;
    }
    blk->generation += 1u;
    return OABC_OK;
}

int oabc_v1_set_default(struct oabc_v1_block *blk, const char *id)
{
    int rc;
    if (blk == 0) {
        return OABC_ERR_ARG;
    }
    rc = oabc_copy_id(blk->default_id, id);
    if (rc != OABC_OK) {
        return rc;
    }
    blk->generation += 1u;
    return OABC_OK;
}

int oabc_v1_reset(struct oabc_v1_block *blk)
{
    if (blk == 0) {
        return OABC_ERR_ARG;
    }
    oab_zero_local(blk->once_id, sizeof(blk->once_id));
    oab_zero_local(blk->default_id, sizeof(blk->default_id));
    blk->generation += 1u;
    return OABC_OK;
}

/* ---- Spec 01 Manifest Path Safety & Semantic Validation ---- */

bool oab_path_is_safe(const char *path)
{
    size_t i = 0u;
    size_t seg_len = 0u;
    size_t seg_dots = 0u;
    size_t total_segs = 0u;

    if ((path == 0) || (path[0] == '\0')) {
        return false;
    }
    /* Reject Windows/DOS drive letters (e.g. C:\...) */
    if ((((path[0] >= 'A') && (path[0] <= 'Z')) || ((path[0] >= 'a') && (path[0] <= 'z'))) &&
        (path[1] == ':'))
    {
        return false;
    }

    for (i = 0u;; i++) {
        char c = path[i];
        if ((c == '/') || (c == '\\') || (c == '\0')) {
            if (seg_len > 0u) {
                if ((seg_len == seg_dots) && ((seg_len == 1u) || (seg_len == 2u))) {
                    return false; /* "." or ".." segment forbidden */
                }
                total_segs++;
                seg_len  = 0u;
                seg_dots = 0u;
            }
            if (c == '\0') {
                break;
            }
        } else {
            if ((unsigned char)c < 0x20u) {
                return false;
            }
            seg_len++;
            if (c == '.') {
                seg_dots++;
            }
        }
    }
    return total_segs > 0u;
}

bool oab_entry_is_guarded(const struct oab_entry *entry)
{
    if (entry == 0) {
        return false;
    }
    if (entry->guard == OAB_GUARD_NEVER) {
        return false;
    }
    if ((entry->type == OAB_ENTRY_WINDOWS) ||
        (entry->type == OAB_ENTRY_ACTION) ||
        (entry->role == OAB_ROLE_MAINTENANCE))
    {
        return false;
    }
    if (entry->guard == OAB_GUARD_ALWAYS) {
        return entry->persistent;
    }
    /* OAB_GUARD_AUTO: enrolls persistent XNU/Linux/EFI primary & rollback entries. */
    return entry->persistent &&
           ((entry->type == OAB_ENTRY_XNU) || (entry->type == OAB_ENTRY_LINUX));
}

static bool oab_opt_path_ok(const char *p)
{
    return (p == 0) || oab_path_is_safe(p);
}

enum oab_manifest_error oab_manifest_validate(const struct oab_manifest *manifest)
{
    size_t i;
    size_t j;
    int default_found = 0;

    if ((manifest == 0) || (manifest->version != OAB_MANIFEST_VERSION)) {
        return OAB_MERR_BAD_VERSION;
    }
    if ((manifest->entries == 0) || (manifest->entry_count == 0u) ||
        (manifest->entry_count > OAB_MANIFEST_MAX_ENTRIES))
    {
        return OAB_MERR_NO_ENTRIES;
    }
    if ((manifest->boot.guard_timeout_sec > 0u) &&
        (manifest->boot.guard_timeout_sec < OAB_MIN_GUARD_TIMEOUT_S))
    {
        return OAB_MERR_BAD_GUARD_TIMEOUT;
    }
    if ((manifest->control.backend == OAB_BACKEND_SDAM_V2) &&
        (manifest->control.flag_offset == manifest->control.guard_offset))
    {
        return OAB_MERR_SDAM_OFFSET_COLLIDE;
    }
    if ((manifest->control.backend == OAB_BACKEND_ESP_FILE) &&
        !oab_path_is_safe(manifest->control.esp_control_path))
    {
        return OAB_MERR_UNSAFE_PATH;
    }

    for (i = 0u; i < manifest->entry_count; i++) {
        const struct oab_entry *e = &manifest->entries[i];

        if ((e->id == 0) || (e->id[0] == '\0')) {
            return OAB_MERR_DEFAULT_NOT_FOUND;
        }
        for (j = i + 1u; j < manifest->entry_count; j++) {
            if (oab_streq_local(e->id, manifest->entries[j].id)) {
                return OAB_MERR_DUPLICATE_ID;
            }
        }

        if ((e->type == OAB_ENTRY_XNU) || (e->type == OAB_ENTRY_LINUX) || (e->type == OAB_ENTRY_EFI)) {
            if ((e->path == 0) || (e->path[0] == '\0')) {
                return OAB_MERR_MISSING_PATH;
            }
        } else if (e->type == OAB_ENTRY_ACTION) {
            if (e->action == OAB_ACTION_NONE) {
                return OAB_MERR_MISSING_ACTION;
            }
        } else if (e->type == OAB_ENTRY_WINDOWS) {
            if (e->guard == OAB_GUARD_ALWAYS) {
                return OAB_MERR_WINDOWS_GUARD_ALWAYS;
            }
        }

        if ((e->guard == OAB_GUARD_ALWAYS) &&
            (!e->persistent || (e->role == OAB_ROLE_MAINTENANCE) || (e->type == OAB_ENTRY_ACTION)))
        {
            return OAB_MERR_NONPERSIST_GUARD;
        }

        if (!oab_opt_path_ok(e->path) || !oab_opt_path_ok(e->initrd) ||
            !oab_opt_path_ok(e->dtb) || !oab_opt_path_ok(e->adt) ||
            !oab_opt_path_ok(e->trustcache))
        {
            return OAB_MERR_UNSAFE_PATH;
        }

        if ((manifest->boot.default_id != 0) && oab_streq_local(e->id, manifest->boot.default_id)) {
            default_found = 1;
            if (!e->enabled) {
                return OAB_MERR_DEFAULT_DISABLED;
            }
            if (e->role == OAB_ROLE_ROLLBACK) {
                return OAB_MERR_DEFAULT_IS_ROLLBACK;
            }
        }

        if ((e->rollback_id != 0) && (e->rollback_id[0] != '\0')) {
            int rb_ok = 0;
            if (oab_streq_local(e->rollback_id, e->id)) {
                return OAB_MERR_BAD_ROLLBACK_REF;
            }
            for (j = 0u; j < manifest->entry_count; j++) {
                const struct oab_entry *rb = &manifest->entries[j];
                if (oab_streq_local(rb->id, e->rollback_id)) {
                    if (rb->enabled && (rb->role == OAB_ROLE_ROLLBACK) && (rb->type == e->type)) {
                        rb_ok = 1;
                    }
                    break;
                }
            }
            if (!rb_ok) {
                return OAB_MERR_BAD_ROLLBACK_REF;
            }
        }
    }

    if (!default_found) {
        return OAB_MERR_DEFAULT_NOT_FOUND;
    }
    return OAB_MERR_OK;
}

/* ---- Label Helpers ---- */

const char *oab_target_name(int target)
{
    switch (target) {
    case OAB_TARGET_STOCK:    return "stock";
    case OAB_TARGET_ANDROID:  return "android";
    case OAB_TARGET_MACOS:    return "macos";
    case OAB_TARGET_FASTBOOT: return "fastboot";
    case OAB_TARGET_UBUNTU:   return "ubuntu";
    default:                  return "unknown";
    }
}

const char *oab_guard_action_name(int action)
{
    switch (action) {
    case OAB_BG_NORMAL:         return "NORMAL";
    case OAB_BG_ROLLBACK:       return "ROLLBACK";
    case OAB_BG_HALT_FASTBOOT:  return "HALT_FASTBOOT";
    case OAB_BG_HALT_SHUTDOWN:  return "HALT_SHUTDOWN";
    case OAB_BG_FOREIGN_BYPASS: return "FOREIGN_BYPASS";
    default:                    return "UNKNOWN";
    }
}

const char *oab_backend_name(enum oab_control_backend backend)
{
    switch (backend) {
    case OAB_BACKEND_UEFI_NVRAM: return "uefi-nvram";
    case OAB_BACKEND_SDAM_V2:    return "sdam-v2";
    case OAB_BACKEND_PSTORE:     return "pstore";
    case OAB_BACKEND_ESP_FILE:   return "esp-file";
    default:                     return "unknown";
    }
}
