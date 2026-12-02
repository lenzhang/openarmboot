/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Spec 02 — Pre-OS Anti-Bootloop Health Guard (SDAM 0x4A) &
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
#ifndef OPENMULTIBOOT_BOOTGUARD_H
#define OPENMULTIBOOT_BOOTGUARD_H

#include <stddef.h>
#include <stdint.h>

#include "bootflag.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Pre-OS Anti-Bootloop Health Guard (SDAM 0x4A) ---- */

#define OMB_GUARD_DEFAULT_PPID       0x071u
#define OMB_GUARD_DEFAULT_OFFSET     0x4Au
#define OMB_GUARD_MAGIC              0x50u
#define OMB_GUARD_MAGIC_MASK         0xF0u
#define OMB_GUARD_COUNT_MASK         0x03u
#define OMB_GUARD_FLAG_ROLLBACK      0x04u
#define OMB_GUARD_FLAG_LAST_FAIL     0x08u
#define OMB_GUARD_FLAGS_MASK         0x0Cu
#define OMB_GUARD_MAX_FAILS          2u
#define OMB_GUARD_LOW_BATT_MV        3600u

enum omb_guard_action {
    OMB_BG_NORMAL         = 0, /* boot primary persistent OS entry */
    OMB_BG_ROLLBACK       = 1, /* boot verified rollback entry */
    OMB_BG_HALT_FASTBOOT  = 2, /* stop loop: bootloader reason + cold reset */
    OMB_BG_HALT_SHUTDOWN  = 3, /* stop loop: clean power-off to protect battery */
    OMB_BG_FOREIGN_BYPASS = 4  /* foreign byte in guard cell: never write, bypass */
};

struct omb_guard_decision {
    enum omb_guard_action action;
    int                   write_byte;
    unsigned              next_byte;
    unsigned              prev_count;
};

/* Returns 1 when `v` is 0x00 clean baseline or carries 0x5x magic nibble; 0 if foreign. */
static inline int omb_guard_ours(unsigned v)
{
    if (v == 0u) {
        return 1;
    }
    if (v > 0xFFu) {
        return 0;
    }
    return (v & OMB_GUARD_MAGIC_MASK) == OMB_GUARD_MAGIC;
}

static inline unsigned omb_guard_count(unsigned v)
{
    if (!omb_guard_ours(v)) {
        return 0u;
    }
    return v & OMB_GUARD_COUNT_MASK;
}

static inline unsigned omb_guard_flags(unsigned v)
{
    if (!omb_guard_ours(v)) {
        return 0u;
    }
    return v & OMB_GUARD_FLAGS_MASK;
}

static inline unsigned omb_guard_encode(unsigned count, unsigned flags)
{
    unsigned c = count & OMB_GUARD_COUNT_MASK;
    unsigned f = flags & OMB_GUARD_FLAGS_MASK;
    return (c || f) ? (OMB_GUARD_MAGIC | c | f) : 0x00u;
}

/* Healthy-boot disarm: sets *out = 0x00 and returns 0 iff `old` is owned; -1 if foreign. */
static inline int omb_guard_clear(unsigned old, unsigned *out)
{
    if ((out == 0) || !omb_guard_ours(old)) {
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
static inline struct omb_guard_decision omb_guard_next_action(
    unsigned v,
    int has_rollback,
    int usb_present,
    unsigned battery_low_mv,
    unsigned low_batt_threshold_mv)
{
    struct omb_guard_decision d;
    unsigned count;
    unsigned threshold = (low_batt_threshold_mv > 0u) ? low_batt_threshold_mv : OMB_GUARD_LOW_BATT_MV;
    int batt_low;

    d.action     = OMB_BG_FOREIGN_BYPASS;
    d.write_byte = 0;
    d.next_byte  = v;
    d.prev_count = 0u;

    if (!omb_guard_ours(v)) {
        return d;
    }

    count        = omb_guard_count(v);
    d.prev_count = count;

    if (count == 0u) {
        d.action     = OMB_BG_NORMAL;
        d.write_byte = 1;
        d.next_byte  = omb_guard_encode(1u, 0u); /* 0x51 */
        return d;
    }

    if ((count == 1u) && has_rollback) {
        d.action     = OMB_BG_ROLLBACK;
        d.write_byte = 1;
        d.next_byte  = omb_guard_encode(2u, OMB_GUARD_FLAG_ROLLBACK); /* 0x56 */
        return d;
    }

    /* count >= 2, or count == 1 without a verified rollback payload: halt the loop. */
    batt_low     = (battery_low_mv > 0u) && (battery_low_mv < threshold);
    d.action     = (usb_present && !batt_low) ? OMB_BG_HALT_FASTBOOT : OMB_BG_HALT_SHUTDOWN;
    d.write_byte = 1;
    /* Reset count to 0 + LAST_FAILED (0x58) so the next manual power-on is NOT locked out. */
    d.next_byte  = omb_guard_encode(0u, OMB_GUARD_FLAG_LAST_FAIL); /* 0x58 */
    return d;
}

/* ---- 48-byte Pre-OS -> UEFI Decision Record Handoff (Spec 02 §3.3) ---- */

#define OMB_DECISION_RECORD_MAGIC   0x4C45535753504950ULL /* "PIPSWSEL", little-endian */
#define OMB_DECISION_RECORD_VERSION 1u
#define OMB_DECISION_RECORD_FIELDS  6u
#define OMB_DECISION_RECORD_BYTES   48u

struct omb_decision_record {
    int                      flag_read_ok;
    uint8_t                  flag_read;
    enum omb_selector_target target;
    int                      key_up;
    int                      key_down;
    int                      wrote_flag;
    uint8_t                  flag_now;
};

static inline void omb_put_le64(uint8_t *dst, uint64_t val)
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

static inline uint64_t omb_get_le64(const uint8_t *src)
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
static inline int omb_decision_record_pack(
    const struct omb_decision_record *rec,
    uint8_t *buf,
    size_t len)
{
    uint64_t fread_slot;
    uint64_t keys_slot;
    uint64_t fnow_slot;

    if ((rec == 0) || (buf == 0) || (len < OMB_DECISION_RECORD_BYTES)) {
        return -1;
    }
    fread_slot = ((uint64_t)(rec->flag_read_ok ? 1u : 0u) << 8) | (uint64_t)rec->flag_read;
    keys_slot  = ((uint64_t)(rec->key_up ? 1u : 0u)) | ((uint64_t)(rec->key_down ? 1u : 0u) << 1);
    fnow_slot  = ((uint64_t)(rec->wrote_flag ? 1u : 0u) << 32) | (uint64_t)rec->flag_now;

    omb_put_le64(buf + 8u,  (uint64_t)OMB_DECISION_RECORD_VERSION);
    omb_put_le64(buf + 16u, fread_slot);
    omb_put_le64(buf + 24u, (uint64_t)(uint32_t)rec->target);
    omb_put_le64(buf + 32u, keys_slot);
    omb_put_le64(buf + 40u, fnow_slot);
    omb_put_le64(buf + 0u,  OMB_DECISION_RECORD_MAGIC);
    return 0;
}

/*
 * Resolve UEFI picker preferred target from a raw Decision Record.
 * Returns 0 and writes *target_out when record is valid & fresh (magic + version match
 * AND low byte of flag_now equals live_flag AND target is MACOS or UBUNTU);
 * returns -1 when stale/invalid (caller falls back to manifest boot.default).
 */
static inline int omb_decision_record_resolve(
    const uint8_t *buf,
    size_t len,
    uint8_t live_flag,
    int record_valid,
    enum omb_selector_target *target_out)
{
    uint64_t magic;
    uint64_t version;
    uint64_t target_val;
    uint64_t fnow;

    if (!record_valid || (buf == 0) || (target_out == 0) || (len < OMB_DECISION_RECORD_BYTES)) {
        return -1;
    }
    magic      = omb_get_le64(buf + 0u);
    version    = omb_get_le64(buf + 8u);
    target_val = omb_get_le64(buf + 24u);
    fnow       = omb_get_le64(buf + 40u);

    if ((magic != OMB_DECISION_RECORD_MAGIC) || (version != OMB_DECISION_RECORD_VERSION)) {
        return -1;
    }
    if ((uint8_t)(fnow & 0xFFu) != live_flag) {
        return -1;
    }
    if (target_val == (uint64_t)OMB_TARGET_MACOS) {
        *target_out = OMB_TARGET_MACOS;
        return 0;
    }
    if (target_val == (uint64_t)OMB_TARGET_UBUNTU) {
        *target_out = OMB_TARGET_UBUNTU;
        return 0;
    }
    return -1;
}

#ifdef __cplusplus
}
#endif

#endif /* OPENMULTIBOOT_BOOTGUARD_H */
