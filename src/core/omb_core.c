/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Core Freestanding C11 Library (`libopenmultiboot.a`).
 *
 * Strictly freestanding: zero libc calls, zero heap allocation, zero FP/SIMD.
 * Implements OMBCv1 64-byte Control Block + IEEE CRC-32, manifest invariant
 * validator, and human-readable protocol name helpers.
 */

#include "openmultiboot/bootflag.h"
#include "openmultiboot/bootguard.h"
#include "openmultiboot/manifest.h"
#include "openmultiboot/ombc_v1.h"

/* ---- Freestanding internal byte/string helpers ---- */

static size_t omb_strnlen_local(const char *s, size_t max_len)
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

static int omb_streq_local(const char *a, const char *b)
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

static void omb_zero_local(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void omb_put_le16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void omb_put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t omb_get_le16(const uint8_t *src)
{
    return (uint16_t)(((uint16_t)src[0]) | ((uint16_t)src[1] << 8));
}

static uint32_t omb_get_le32(const uint8_t *src)
{
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

/* ---- Spec 02 Profile B: OMBCv1 64-byte Control Block ---- */

static const uint8_t OMBC_V1_MAGIC_BYTES[8] = {
    'O', 'M', 'B', 'C', 'v', '1', 0x00u, 0x00u
};

uint32_t ombc_crc32_ieee(const uint8_t *data, size_t len)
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

void ombc_v1_init(struct ombc_v1_block *blk)
{
    if (blk == 0) {
        return;
    }
    omb_zero_local(blk, sizeof(*blk));
    blk->version         = OMBC_V1_VERSION;
    blk->guard_max_fails = OMB_GUARD_MAX_FAILS;
}

int ombc_v1_pack(const struct ombc_v1_block *blk, uint8_t out[OMBC_V1_SIZE])
{
    size_t i;
    size_t once_len;
    size_t def_len;
    uint32_t crc;

    if ((blk == 0) || (out == 0)) {
        return OMBC_ERR_ARG;
    }

    once_len = omb_strnlen_local(blk->once_id, OMBC_V1_ID_MAX_BYTES + 1u);
    def_len  = omb_strnlen_local(blk->default_id, OMBC_V1_ID_MAX_BYTES + 1u);
    if ((once_len > OMBC_V1_ID_MAX_BYTES) || (def_len > OMBC_V1_ID_MAX_BYTES)) {
        return OMBC_ERR_ID_LEN;
    }

    omb_zero_local(out, OMBC_V1_SIZE);
    for (i = 0u; i < 8u; i++) {
        out[i] = OMBC_V1_MAGIC_BYTES[i];
    }
    omb_put_le16(out + 8u, blk->version);
    omb_put_le16(out + 10u, blk->flags);
    omb_put_le32(out + 12u, blk->generation);
    out[16u] = blk->guard_fail_count;
    out[17u] = blk->guard_max_fails;
    omb_put_le16(out + 18u, 0u);
    for (i = 0u; i < once_len; i++) {
        out[20u + i] = (uint8_t)blk->once_id[i];
    }
    for (i = 0u; i < def_len; i++) {
        out[36u + i] = (uint8_t)blk->default_id[i];
    }
    omb_put_le64(out + 52u, blk->last_error_code);

    crc = ombc_crc32_ieee(out, OMBC_V1_CRC_OFFSET);
    omb_put_le32(out + OMBC_V1_CRC_OFFSET, crc);
    return OMBC_OK;
}

int ombc_v1_unpack(const uint8_t raw[OMBC_V1_SIZE], struct ombc_v1_block *blk)
{
    size_t i;
    uint8_t any_nonzero = 0u;
    uint16_t version;
    uint32_t stored_crc;
    uint32_t calc_crc;

    if ((raw == 0) || (blk == 0)) {
        return OMBC_ERR_ARG;
    }

    for (i = 0u; i < OMBC_V1_SIZE; i++) {
        any_nonzero |= raw[i];
    }
    if (any_nonzero == 0u) {
        ombc_v1_init(blk);
        return OMBC_OK;
    }

    for (i = 0u; i < 8u; i++) {
        if (raw[i] != OMBC_V1_MAGIC_BYTES[i]) {
            return OMBC_ERR_MAGIC;
        }
    }

    version = omb_get_le16(raw + 8u);
    if (version != OMBC_V1_VERSION) {
        return OMBC_ERR_VERSION;
    }

    stored_crc = omb_get_le32(raw + OMBC_V1_CRC_OFFSET);
    calc_crc   = ombc_crc32_ieee(raw, OMBC_V1_CRC_OFFSET);
    if (stored_crc != calc_crc) {
        return OMBC_ERR_CRC;
    }

    omb_zero_local(blk, sizeof(*blk));
    blk->version          = version;
    blk->flags            = omb_get_le16(raw + 10u);
    blk->generation       = omb_get_le32(raw + 12u);
    blk->guard_fail_count = raw[16u];
    blk->guard_max_fails  = raw[17u];
    for (i = 0u; i < OMBC_V1_ID_MAX_BYTES; i++) {
        if (raw[20u + i] == 0u) {
            break;
        }
        blk->once_id[i] = (char)raw[20u + i];
    }
    blk->once_id[OMBC_V1_ID_MAX_BYTES] = '\0';
    for (i = 0u; i < OMBC_V1_ID_MAX_BYTES; i++) {
        if (raw[36u + i] == 0u) {
            break;
        }
        blk->default_id[i] = (char)raw[36u + i];
    }
    blk->default_id[OMBC_V1_ID_MAX_BYTES] = '\0';
    blk->last_error_code = omb_get_le64(raw + 52u);
    return OMBC_OK;
}

int ombc_v1_consume_once(
    struct ombc_v1_block *blk,
    char target_out[OMBC_V1_ID_MAX_BYTES + 1u],
    int *mutated)
{
    size_t i;
    if ((blk == 0) || (target_out == 0) || (mutated == 0)) {
        return OMBC_ERR_ARG;
    }
    omb_zero_local(target_out, OMBC_V1_ID_MAX_BYTES + 1u);

    if (blk->once_id[0] != '\0') {
        for (i = 0u; (i < OMBC_V1_ID_MAX_BYTES) && (blk->once_id[i] != '\0'); i++) {
            target_out[i] = blk->once_id[i];
        }
        omb_zero_local(blk->once_id, sizeof(blk->once_id));
        blk->generation += 1u;
        *mutated = 1;
        return OMBC_OK;
    }

    for (i = 0u; (i < OMBC_V1_ID_MAX_BYTES) && (blk->default_id[i] != '\0'); i++) {
        target_out[i] = blk->default_id[i];
    }
    *mutated = 0;
    return OMBC_OK;
}

static int ombc_copy_id(char dst[OMBC_V1_ID_MAX_BYTES + 1u], const char *id)
{
    size_t len;
    size_t i;

    if (id == 0) {
        omb_zero_local(dst, OMBC_V1_ID_MAX_BYTES + 1u);
        return OMBC_OK;
    }
    len = omb_strnlen_local(id, OMBC_V1_ID_MAX_BYTES + 1u);
    if (len > OMBC_V1_ID_MAX_BYTES) {
        return OMBC_ERR_ID_LEN;
    }
    omb_zero_local(dst, OMBC_V1_ID_MAX_BYTES + 1u);
    for (i = 0u; i < len; i++) {
        dst[i] = id[i];
    }
    return OMBC_OK;
}

int ombc_v1_set_once(struct ombc_v1_block *blk, const char *id)
{
    int rc;
    if (blk == 0) {
        return OMBC_ERR_ARG;
    }
    rc = ombc_copy_id(blk->once_id, id);
    if (rc != OMBC_OK) {
        return rc;
    }
    blk->generation += 1u;
    return OMBC_OK;
}

int ombc_v1_set_default(struct ombc_v1_block *blk, const char *id)
{
    int rc;
    if (blk == 0) {
        return OMBC_ERR_ARG;
    }
    rc = ombc_copy_id(blk->default_id, id);
    if (rc != OMBC_OK) {
        return rc;
    }
    blk->generation += 1u;
    return OMBC_OK;
}

int ombc_v1_reset(struct ombc_v1_block *blk)
{
    if (blk == 0) {
        return OMBC_ERR_ARG;
    }
    omb_zero_local(blk->once_id, sizeof(blk->once_id));
    omb_zero_local(blk->default_id, sizeof(blk->default_id));
    blk->generation += 1u;
    return OMBC_OK;
}

/* ---- Spec 01 Manifest Path Safety & Semantic Validation ---- */

bool omb_path_is_safe(const char *path)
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

bool omb_entry_is_guarded(const struct omb_entry *entry)
{
    if (entry == 0) {
        return false;
    }
    if (entry->guard == OMB_GUARD_NEVER) {
        return false;
    }
    if ((entry->type == OMB_ENTRY_WINDOWS) ||
        (entry->type == OMB_ENTRY_ACTION) ||
        (entry->role == OMB_ROLE_MAINTENANCE))
    {
        return false;
    }
    if (entry->guard == OMB_GUARD_ALWAYS) {
        return entry->persistent;
    }
    /* OMB_GUARD_AUTO: enrolls persistent XNU/Linux/EFI primary & rollback entries. */
    return entry->persistent &&
           ((entry->type == OMB_ENTRY_XNU) || (entry->type == OMB_ENTRY_LINUX));
}

static bool omb_opt_path_ok(const char *p)
{
    return (p == 0) || omb_path_is_safe(p);
}

enum omb_manifest_error omb_manifest_validate(const struct omb_manifest *manifest)
{
    size_t i;
    size_t j;
    int default_found = 0;

    if ((manifest == 0) || (manifest->version != OMB_MANIFEST_VERSION)) {
        return OMB_MERR_BAD_VERSION;
    }
    if ((manifest->entries == 0) || (manifest->entry_count == 0u) ||
        (manifest->entry_count > OMB_MANIFEST_MAX_ENTRIES))
    {
        return OMB_MERR_NO_ENTRIES;
    }
    if ((manifest->boot.guard_timeout_sec > 0u) &&
        (manifest->boot.guard_timeout_sec < OMB_MIN_GUARD_TIMEOUT_S))
    {
        return OMB_MERR_BAD_GUARD_TIMEOUT;
    }
    if ((manifest->control.backend == OMB_BACKEND_SDAM_V2) &&
        (manifest->control.flag_offset == manifest->control.guard_offset))
    {
        return OMB_MERR_SDAM_OFFSET_COLLIDE;
    }
    if ((manifest->control.backend == OMB_BACKEND_ESP_FILE) &&
        !omb_path_is_safe(manifest->control.esp_control_path))
    {
        return OMB_MERR_UNSAFE_PATH;
    }

    for (i = 0u; i < manifest->entry_count; i++) {
        const struct omb_entry *e = &manifest->entries[i];

        if ((e->id == 0) || (e->id[0] == '\0')) {
            return OMB_MERR_DEFAULT_NOT_FOUND;
        }
        for (j = i + 1u; j < manifest->entry_count; j++) {
            if (omb_streq_local(e->id, manifest->entries[j].id)) {
                return OMB_MERR_DUPLICATE_ID;
            }
        }

        if ((e->type == OMB_ENTRY_XNU) || (e->type == OMB_ENTRY_LINUX) || (e->type == OMB_ENTRY_EFI)) {
            if ((e->path == 0) || (e->path[0] == '\0')) {
                return OMB_MERR_MISSING_PATH;
            }
        } else if (e->type == OMB_ENTRY_ACTION) {
            if (e->action == OMB_ACTION_NONE) {
                return OMB_MERR_MISSING_ACTION;
            }
        } else if (e->type == OMB_ENTRY_WINDOWS) {
            if (e->guard == OMB_GUARD_ALWAYS) {
                return OMB_MERR_WINDOWS_GUARD_ALWAYS;
            }
        }

        if ((e->guard == OMB_GUARD_ALWAYS) &&
            (!e->persistent || (e->role == OMB_ROLE_MAINTENANCE) || (e->type == OMB_ENTRY_ACTION)))
        {
            return OMB_MERR_NONPERSIST_GUARD;
        }

        if (!omb_opt_path_ok(e->path) || !omb_opt_path_ok(e->initrd) ||
            !omb_opt_path_ok(e->dtb) || !omb_opt_path_ok(e->adt) ||
            !omb_opt_path_ok(e->trustcache))
        {
            return OMB_MERR_UNSAFE_PATH;
        }

        if ((manifest->boot.default_id != 0) && omb_streq_local(e->id, manifest->boot.default_id)) {
            default_found = 1;
            if (!e->enabled) {
                return OMB_MERR_DEFAULT_DISABLED;
            }
            if (e->role == OMB_ROLE_ROLLBACK) {
                return OMB_MERR_DEFAULT_IS_ROLLBACK;
            }
        }

        if ((e->rollback_id != 0) && (e->rollback_id[0] != '\0')) {
            int rb_ok = 0;
            if (omb_streq_local(e->rollback_id, e->id)) {
                return OMB_MERR_BAD_ROLLBACK_REF;
            }
            for (j = 0u; j < manifest->entry_count; j++) {
                const struct omb_entry *rb = &manifest->entries[j];
                if (omb_streq_local(rb->id, e->rollback_id)) {
                    if (rb->enabled && (rb->role == OMB_ROLE_ROLLBACK) && (rb->type == e->type)) {
                        rb_ok = 1;
                    }
                    break;
                }
            }
            if (!rb_ok) {
                return OMB_MERR_BAD_ROLLBACK_REF;
            }
        }
    }

    if (!default_found) {
        return OMB_MERR_DEFAULT_NOT_FOUND;
    }
    return OMB_MERR_OK;
}

/* ---- Label Helpers ---- */

const char *omb_target_name(int target)
{
    switch (target) {
    case OMB_TARGET_STOCK:    return "stock";
    case OMB_TARGET_ANDROID:  return "android";
    case OMB_TARGET_MACOS:    return "macos";
    case OMB_TARGET_FASTBOOT: return "fastboot";
    case OMB_TARGET_UBUNTU:   return "ubuntu";
    default:                  return "unknown";
    }
}

const char *omb_guard_action_name(int action)
{
    switch (action) {
    case OMB_BG_NORMAL:         return "NORMAL";
    case OMB_BG_ROLLBACK:       return "ROLLBACK";
    case OMB_BG_HALT_FASTBOOT:  return "HALT_FASTBOOT";
    case OMB_BG_HALT_SHUTDOWN:  return "HALT_SHUTDOWN";
    case OMB_BG_FOREIGN_BYPASS: return "FOREIGN_BYPASS";
    default:                    return "UNKNOWN";
    }
}

const char *omb_backend_name(enum omb_control_backend backend)
{
    switch (backend) {
    case OMB_BACKEND_UEFI_NVRAM: return "uefi-nvram";
    case OMB_BACKEND_SDAM_V2:    return "sdam-v2";
    case OMB_BACKEND_PSTORE:     return "pstore";
    case OMB_BACKEND_ESP_FILE:   return "esp-file";
    default:                     return "unknown";
    }
}
