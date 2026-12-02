/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Spec 02 Profile B — Generic 64-byte Control Block (`OABCv1`).
 *
 * Cross-platform, alignment-free, little-endian control block with IEEE CRC-32
 * integrity verification for UEFI NVRAM, pstore, and ESP control-file backends.
 * Pure freestanding C11, zero library calls.
 */
#ifndef OPENARMBOOT_OABC_V1_H
#define OPENARMBOOT_OABC_V1_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OABC_V1_SIZE                64u
#define OABC_V1_CRC_OFFSET          60u
#define OABC_V1_VERSION             1u
#define OABC_V1_ID_MAX_BYTES        16u

#define OABC_V1_FLAG_USING_ROLLBACK 0x0001u
#define OABC_V1_FLAG_LAST_FAILED    0x0002u

/* Wire status codes. */
enum oabc_status {
    OABC_OK           = 0,
    OABC_ERR_ARG      = -1,
    OABC_ERR_SIZE     = -2,
    OABC_ERR_MAGIC    = -3,
    OABC_ERR_VERSION  = -4,
    OABC_ERR_CRC      = -5,
    OABC_ERR_ID_LEN   = -6
};

struct oabc_v1_block {
    uint16_t version;
    uint16_t flags;
    uint32_t generation;
    uint8_t  guard_fail_count;
    uint8_t  guard_max_fails;
    char     once_id[OABC_V1_ID_MAX_BYTES + 1u];    /* NUL-terminated host string */
    char     default_id[OABC_V1_ID_MAX_BYTES + 1u]; /* NUL-terminated host string */
    uint64_t last_error_code;
};

/* Freestanding IEEE 802.3 CRC-32 (polynomial 0xEDB88320, matches zlib.crc32). */
uint32_t oabc_crc32_ieee(const uint8_t *data, size_t len);

/* Initialize a clean baseline OABCv1 control block. */
void oabc_v1_init(struct oabc_v1_block *blk);

/* Pack `blk` into a 64-byte wire buffer with trailing IEEE CRC-32. */
int oabc_v1_pack(const struct oabc_v1_block *blk, uint8_t out[OABC_V1_SIZE]);

/*
 * Unpack a 64-byte wire buffer into `blk`.
 * An all-zero 64-byte buffer decodes as a clean baseline block (OABC_OK).
 * Any non-zero buffer with invalid magic, version, or CRC-32 returns an error.
 */
int oabc_v1_unpack(const uint8_t raw[OABC_V1_SIZE], struct oabc_v1_block *blk);

/*
 * Atomically consume `once_id` from `blk`:
 *   - If `once_id` is non-empty: copies it into `target_out`, clears `blk->once_id`,
 *     increments `blk->generation`, and sets `*mutated = 1`.
 *   - Otherwise: copies `default_id` (may be empty) into `target_out` and sets `*mutated = 0`.
 */
int oabc_v1_consume_once(
    struct oabc_v1_block *blk,
    char target_out[OABC_V1_ID_MAX_BYTES + 1u],
    int *mutated);

/* Copy up to 16-byte ID into once_id / default_id and bump generation. */
int oabc_v1_set_once(struct oabc_v1_block *blk, const char *id);
int oabc_v1_set_default(struct oabc_v1_block *blk, const char *id);
int oabc_v1_reset(struct oabc_v1_block *blk);

#ifdef __cplusplus
}
#endif

#endif /* OPENARMBOOT_OABC_V1_H */
