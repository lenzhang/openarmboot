/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot portable OABCv1 backend for a fixed 64-byte control region
 * on a FAT32 EFI System Partition (spec 02 Profile B, ESP file flavor).
 *
 * Fully freestanding-friendly: the backend itself performs ZERO libc calls,
 * ZERO heap allocation and keeps all state in caller-owned static storage.
 * Raw block I/O is injected through `struct oab_esp_io_ops`, so the SAME
 * .c compiles unchanged for UEFI firmware (Block I/O protocol wrapper) and
 * host unit tests (RAM disk). The 64-byte OABCv1 wire buffer is passed
 * through unmodified: the picker performs `oabc_v1_unpack` and the strict
 * corrupt-cell refusal itself.
 */
#ifndef BOARDS_GENERIC_UEFI_ESP_OAB_ESP_BACKEND_H
#define BOARDS_GENERIC_UEFI_ESP_OAB_ESP_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#include "../../edk2/OpenArmBootPkg/Include/Library/OpenArmBootPickerLib.h"

/*
 * One block (sector) of the ESP holds the 64-byte control block at its
 * start, so the fixed region always fits inside a single 512-byte block.
 * Callers whose block device uses a larger physical block size still
 * satisfy `read_blocks`/`write_blocks` with `count = 1`.
 */
#define OAB_ESP_BLOCK_SIZE        512u

/* Backend status codes (all failures are negative; picker treats <0 as I/O). */
#define OAB_ESP_OK                0
#define OAB_ESP_ERR_ARG           -1
#define OAB_ESP_ERR_IO            -2
#define OAB_ESP_ERR_VERIFY        -3 /* write completed but read-back mismatch */

/*
 * Caller-injected raw block transport. `read_blocks` fills `count` blocks
 * starting at `lba`; `write_blocks` writes `count` blocks. Both return 0 on
 * success and <0 on failure. `control_lba` is the LBA holding the fixed
 * 64-byte control region (for an ESP file, the platform maps the
 * pre-allocated contiguous file's first byte to this LBA).
 */
struct oab_esp_io_ops {
    void *ctx;
    int (*read_blocks)(void *ctx, uint64_t lba, uint8_t *buf, uint32_t count);
    int (*write_blocks)(void *ctx, uint64_t lba, const uint8_t *buf, uint32_t count);
    uint64_t control_lba;
};

/*
 * Caller-injected platform hooks. Every field may be NULL:
 *   battery_mv NULL    -> 0 mV (voltage unknown; guard treats it as not low)
 *   usb_present NULL   -> 0 (absent; tripped guard halts to SHUTDOWN)
 *   power_off NULL     -> picker falls back to reboot (or skips the action)
 *   reboot NULL        -> reset action skipped by the picker
 *   launch NULL        -> backend reports boot failure (-1) with a log line
 *   log NULL           -> diagnostics silently dropped
 */
struct oab_esp_platform_ops {
    void *ctx;
    unsigned (*battery_mv)(void *ctx);
    int (*usb_present)(void *ctx);
    void (*power_off)(void *ctx);
    void (*reboot)(void *ctx);
    void (*enter_fastboot)(void *ctx);
    int (*launch)(void *ctx, const struct oab_entry *entry);
    void (*log)(void *ctx, const char *msg);
};

/* Backend instance context (allocate statically; never move after init). */
struct oab_esp_ctx {
    const struct oab_esp_io_ops       *io;       /* raw block transport   */
    const struct oab_esp_platform_ops *platform; /* power/launch/sensors  */
    unsigned last_error;                         /* last failure code     */
    unsigned read_count;                         /* diagnostics           */
    unsigned write_count;                        /* diagnostics           */
    unsigned verify_fail_count;                  /* diagnostics           */
};

/* OAB_BACKEND_OPS hook functions (install with oab_esp_backend_fill_ops). */
int      oab_esp_control_read(void *ctx, uint8_t raw[OABC_V1_SIZE]);
int      oab_esp_control_write_verified(void *ctx, const uint8_t raw[OABC_V1_SIZE]);
unsigned oab_esp_battery_mv(void *ctx);
int      oab_esp_usb_present(void *ctx);
void     oab_esp_power_off(void *ctx);
void     oab_esp_reboot(void *ctx);
void     oab_esp_enter_fastboot(void *ctx);
int      oab_esp_launch(void *ctx, const struct oab_entry *entry);

/* Static, zero-libc ops template (ctx NULL; fill before use). */
extern const struct oab_backend_ops oab_esp_backend_ops_template;

/* Copy the template into `ops` field-by-field and bind `ctx`. The ctx and
 * the io/platform structs it points to MUST NOT move after oab_picker_init. */
void oab_esp_backend_fill_ops(struct oab_backend_ops *ops, struct oab_esp_ctx *ctx);

#endif /* BOARDS_GENERIC_UEFI_ESP_OAB_ESP_BACKEND_H */
