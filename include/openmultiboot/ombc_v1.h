/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Spec 02 Profile B — Generic 64-byte Control Block (`OMBCv1`).
 *
 * Cross-platform, alignment-free, little-endian control block with IEEE CRC-32
 * integrity verification for UEFI NVRAM, pstore, and ESP control-file backends.
 * Pure freestanding C11, zero library calls.
 */
#ifndef OPENMULTIBOOT_OMBC_V1_H
#define OPENMULTIBOOT_OMBC_V1_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMBC_V1_SIZE                64u
#define OMBC_V1_CRC_OFFSET          60u
#define OMBC_V1_VERSION             1u
#define OMBC_V1_ID_MAX_BYTES        16u

#define OMBC_V1_FLAG_USING_ROLLBACK 0x0001u
#define OMBC_V1_FLAG_LAST_FAILED    0x0002u

/* Wire status codes. */
enum ombc_status {
    OMBC_OK           = 0,
    OMBC_ERR_ARG      = -1,
    OMBC_ERR_SIZE     = -2,
    OMBC_ERR_MAGIC    = -3,
    OMBC_ERR_VERSION  = -4,
    OMBC_ERR_CRC      = -5,
    OMBC_ERR_ID_LEN   = -6
};

struct ombc_v1_block {
    uint16_t version;
    uint16_t flags;
    uint32_t generation;
    uint8_t  guard_fail_count;
    uint8_t  guard_max_fails;
    char     once_id[OMBC_V1_ID_MAX_BYTES + 1u];    /* NUL-terminated host string */
    char     default_id[OMBC_V1_ID_MAX_BYTES + 1u]; /* NUL-terminated host string */
    uint64_t last_error_code;
};

/* Freestanding IEEE 802.3 CRC-32 (polynomial 0xEDB88320, matches zlib.crc32). */
uint32_t ombc_crc32_ieee(const uint8_t *data, size_t len);

/* Initialize a clean baseline OMBCv1 control block. */
void ombc_v1_init(struct ombc_v1_block *blk);

/* Pack `blk` into a 64-byte wire buffer with trailing IEEE CRC-32. */
int ombc_v1_pack(const struct ombc_v1_block *blk, uint8_t out[OMBC_V1_SIZE]);

/*
 * Unpack a 64-byte wire buffer into `blk`.
 * An all-zero 64-byte buffer decodes as a clean baseline block (OMBC_OK).
 * Any non-zero buffer with invalid magic, version, or CRC-32 returns an error.
 */
int ombc_v1_unpack(const uint8_t raw[OMBC_V1_SIZE], struct ombc_v1_block *blk);

/*
 * Atomically consume `once_id` from `blk`:
 *   - If `once_id` is non-empty: copies it into `target_out`, clears `blk->once_id`,
 *     increments `blk->generation`, and sets `*mutated = 1`.
 *   - Otherwise: copies `default_id` (may be empty) into `target_out` and sets `*mutated = 0`.
 */
int ombc_v1_consume_once(
    struct ombc_v1_block *blk,
    char target_out[OMBC_V1_ID_MAX_BYTES + 1u],
    int *mutated);

/* Copy up to 16-byte ID into once_id / default_id and bump generation. */
int ombc_v1_set_once(struct ombc_v1_block *blk, const char *id);
int ombc_v1_set_default(struct ombc_v1_block *blk, const char *id);
int ombc_v1_reset(struct ombc_v1_block *blk);

#ifdef __cplusplus
}
#endif

#endif /* OPENMULTIBOOT_OMBC_V1_H */
