/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Spec 02 — Pre-OS Anti-Bootloop Health Guard (SDAM 0x4A) &
 * 48-byte Pre-OS -> UEFI Decision Record Handoff (C11 Freestanding).
 *
 * Pure freestanding C11, zero library calls, alignment-free little-endian codecs.
 *
 * Guard byte encoding (SDAM offset 0x4A):
 *   0x00                       clean / idle (0 failed attempts)
 *   0x50 | (count & 3) | flags owned: magic high nibble 0x5, count in 0..3,
 *                              bit 2 (0x04) = USING_ROLLBACK,
 *                              bit 3 (0x08) = LAST_FAILED
 *   anything else              foreign: NEVER written; guard degrades to read-only bypass
 */
#ifndef OPENARMBOOT_BOOTGUARD_H
#define OPENARMBOOT_BOOTGUARD_H

#include <stddef.h>
#include <stdint.h>

#include "bootflag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Pre-OS Anti-Bootloop Health Guard (SDAM 0x4A) ---- */

#define OAB_GUARD_DEFAULT_PPID       0x071u
#define OAB_GUARD_DEFAULT_OFFSET     0x4Au
#define OAB_GUARD_MAGIC              0x50u
#define OAB_GUARD_MAGIC_MASK         0xF0u
#define OAB_GUARD_COUNT_MASK         0x03u
#define OAB_GUARD_FLAG_ROLLBACK      0x04u
#define OAB_GUARD_FLAG_LAST_FAIL     0x08u
#define OAB_GUARD_FLAGS_MASK         0x0Cu
#define OAB_GUARD_MAX_FAILS          2u
#define OAB_GUARD_LOW_BATT_MV        3600u

enum oab_guard_action {
    OAB_BG_NORMAL         = 0, /* boot primary persistent OS entry */
    OAB_BG_ROLLBACK       = 1, /* boot verified rollback entry */
    OAB_BG_HALT_FASTBOOT  = 2, /* stop loop: bootloader reason + cold reset */
    OAB_BG_HALT_SHUTDOWN  = 3, /* stop loop: clean power-off to protect battery */
    OAB_BG_FOREIGN_BYPASS = 4  /* foreign byte in guard cell: never write, bypass */
};

struct oab_guard_decision {
    enum oab_guard_action action;
    int                   write_byte;
    unsigned              next_byte;
    unsigned              prev_count;
};

/* Returns 1 when `v` is 0x00 clean baseline or carries 0x5x magic nibble; 0 if foreign. */
static inline int oab_guard_ours(unsigned v)
{
    if (v == 0u) {
        return 1;
    }
    if (v > 0xFFu) {
        return 0;
    }
    return (v & OAB_GUARD_MAGIC_MASK) == OAB_GUARD_MAGIC;
}

static inline unsigned oab_guard_count(unsigned v)
{
    if (!oab_guard_ours(v)) {
        return 0u;
    }
    return v & OAB_GUARD_COUNT_MASK;
}

static inline unsigned oab_guard_flags(unsigned v)
{
    if (!oab_guard_ours(v)) {
        return 0u;
    }
    return v & OAB_GUARD_FLAGS_MASK;
}

static inline unsigned oab_guard_encode(unsigned count, unsigned flags)
{
    unsigned c = count & OAB_GUARD_COUNT_MASK;
    unsigned f = flags & OAB_GUARD_FLAGS_MASK;
    return (c || f) ? (OAB_GUARD_MAGIC | c | f) : 0x00u;
}

/* Healthy-boot disarm: sets *out = 0x00 and returns 0 iff `old` is owned; -1 if foreign. */
static inline int oab_guard_clear(unsigned old, unsigned *out)
{
    if ((out == 0) || !oab_guard_ours(old)) {
        return -1;
    }
    *out = 0x00u;
    return 0;
}

/*
 * Evaluate pre-OS anti-bootloop transition from current byte `v`.
 * Never requests a write when `v` is foreign.
 * `battery_low_mv`: 0 = unknown/not low, 1..(threshold-1) = critically low (forces SHUTDOWN),
 * >= threshold = battery OK (follows usb_present).
 */
static inline struct oab_guard_decision oab_guard_next_action(
    unsigned v,
    int has_rollback,
    int usb_present,
    unsigned battery_low_mv,
    unsigned low_batt_threshold_mv)
{
    struct oab_guard_decision d;
    unsigned count;
    unsigned threshold = (low_batt_threshold_mv > 0u) ? low_batt_threshold_mv : OAB_GUARD_LOW_BATT_MV;
    int batt_low;

    d.action     = OAB_BG_FOREIGN_BYPASS;
    d.write_byte = 0;
    d.next_byte  = v;
    d.prev_count = 0u;

    if (!oab_guard_ours(v)) {
        return d;
    }

    count        = oab_guard_count(v);
    d.prev_count = count;

    if (count == 0u) {
        d.action     = OAB_BG_NORMAL;
        d.write_byte = 1;
        d.next_byte  = oab_guard_encode(1u, 0u); /* 0x51 */
        return d;
    }

    if ((count == 1u) && has_rollback) {
        d.action     = OAB_BG_ROLLBACK;
        d.write_byte = 1;
        d.next_byte  = oab_guard_encode(2u, OAB_GUARD_FLAG_ROLLBACK); /* 0x56 */
        return d;
    }

    /* count >= 2, or count == 1 without a verified rollback payload: halt the loop. */
    batt_low     = (battery_low_mv > 0u) && (battery_low_mv < threshold);
    d.action     = (usb_present && !batt_low) ? OAB_BG_HALT_FASTBOOT : OAB_BG_HALT_SHUTDOWN;
    d.write_byte = 1;
    /* Reset count to 0 + LAST_FAILED (0x58) so the next manual power-on is NOT locked out. */
    d.next_byte  = oab_guard_encode(0u, OAB_GUARD_FLAG_LAST_FAIL); /* 0x58 */
    return d;
}

/* ---- 48-byte Pre-OS -> UEFI Decision Record Handoff (Spec 02 §3.3) ---- */

#define OAB_DECISION_RECORD_MAGIC   0x4C45535753504950ULL /* "PIPSWSEL", little-endian */
#define OAB_DECISION_RECORD_VERSION 1u
#define OAB_DECISION_RECORD_FIELDS  6u
#define OAB_DECISION_RECORD_BYTES   48u

struct oab_decision_record {
    int                      flag_read_ok;
    uint8_t                  flag_read;
    enum oab_selector_target target;
    int                      key_up;
    int                      key_down;
    int                      wrote_flag;
    uint8_t                  flag_now;
};

static inline void oab_put_le64(uint8_t *dst, uint64_t val)
{
    dst[0] = (uint8_t)(val & 0xFFu);
    dst[1] = (uint8_t)((val >> 8) & 0xFFu);
    dst[2] = (uint8_t)((val >> 16) & 0xFFu);
    dst[3] = (uint8_t)((val >> 24) & 0xFFu);
    dst[4] = (uint8_t)((val >> 32) & 0xFFu);
    dst[5] = (uint8_t)((val >> 40) & 0xFFu);
    dst[6] = (uint8_t)((val >> 48) & 0xFFu);
    dst[7] = (uint8_t)((val >> 56) & 0xFFu);
}

static inline uint64_t oab_get_le64(const uint8_t *src)
{
    return ((uint64_t)src[0]) |
           ((uint64_t)src[1] << 8) |
           ((uint64_t)src[2] << 16) |
           ((uint64_t)src[3] << 24) |
           ((uint64_t)src[4] << 32) |
           ((uint64_t)src[5] << 40) |
           ((uint64_t)src[6] << 48) |
           ((uint64_t)src[7] << 56);
}

/* Pack 48-byte Decision Record (writes slots 1..5 first, magic slot 0 LAST). */
static inline int oab_decision_record_pack(
    const struct oab_decision_record *rec,
    uint8_t *buf,
    size_t len)
{
    uint64_t fread_slot;
    uint64_t keys_slot;
    uint64_t fnow_slot;

    if ((rec == 0) || (buf == 0) || (len < OAB_DECISION_RECORD_BYTES)) {
        return -1;
    }
    fread_slot = ((uint64_t)(rec->flag_read_ok ? 1u : 0u) << 8) | (uint64_t)rec->flag_read;
    keys_slot  = ((uint64_t)(rec->key_up ? 1u : 0u)) | ((uint64_t)(rec->key_down ? 1u : 0u) << 1);
    fnow_slot  = ((uint64_t)(rec->wrote_flag ? 1u : 0u) << 32) | (uint64_t)rec->flag_now;

    oab_put_le64(buf + 8u,  (uint64_t)OAB_DECISION_RECORD_VERSION);
    oab_put_le64(buf + 16u, fread_slot);
    oab_put_le64(buf + 24u, (uint64_t)(uint32_t)rec->target);
    oab_put_le64(buf + 32u, keys_slot);
    oab_put_le64(buf + 40u, fnow_slot);
    oab_put_le64(buf + 0u,  OAB_DECISION_RECORD_MAGIC);
    return 0;
}

/*
 * Resolve UEFI picker preferred target from a raw Decision Record.
 * Returns 0 and writes *target_out when record is valid & fresh (magic + version match
 * AND low byte of flag_now equals live_flag AND target is MACOS or UBUNTU);
 * returns -1 when stale/invalid (caller falls back to manifest boot.default).
 */
static inline int oab_decision_record_resolve(
    const uint8_t *buf,
    size_t len,
    uint8_t live_flag,
    int record_valid,
    enum oab_selector_target *target_out)
{
    uint64_t magic;
    uint64_t version;
    uint64_t target_val;
    uint64_t fnow;

    if (!record_valid || (buf == 0) || (target_out == 0) || (len < OAB_DECISION_RECORD_BYTES)) {
        return -1;
    }
    magic      = oab_get_le64(buf + 0u);
    version    = oab_get_le64(buf + 8u);
    target_val = oab_get_le64(buf + 24u);
    fnow       = oab_get_le64(buf + 40u);

    if ((magic != OAB_DECISION_RECORD_MAGIC) || (version != OAB_DECISION_RECORD_VERSION)) {
        return -1;
    }
    if ((uint8_t)(fnow & 0xFFu) != live_flag) {
        return -1;
    }
    if (target_val == (uint64_t)OAB_TARGET_MACOS) {
        *target_out = OAB_TARGET_MACOS;
        return 0;
    }
    if (target_val == (uint64_t)OAB_TARGET_UBUNTU) {
        *target_out = OAB_TARGET_UBUNTU;
        return 0;
    }
    return -1;
}

#ifdef __cplusplus
}
#endif

#endif /* OPENARMBOOT_BOOTGUARD_H */
