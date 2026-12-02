/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Board Backend Host Conformance Suite (Phase 4 / WP1).
 *
 * Exercises the two portable BSP backends against injected RAM transports:
 *   - boards/generic-uefi-esp/omb_esp_backend.c   (OMBCv1, RAM-disk ESP)
 *   - boards/qualcomm-sdam-v2/omb_sdam_backend.c  (SDAM v2, RAM cell store)
 * The backend translation units stay freestanding (zero libc); libc is
 * used only here in the test and in the tiny injected RAM I/O
 * implementations. Picker-level integration is driven through the real
 * backends with the full call-order recording, fully deterministic.
 *
 * Compiled under -std=c11 -Wall -Wextra -Werror -pedantic with ASan/UBSan.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "openmultiboot/bootflag.h"
#include "openmultiboot/bootguard.h"
#include "openmultiboot/manifest.h"
#include "openmultiboot/ombc_v1.h"

#include "../edk2/OpenMultiBootPkg/Include/Library/OpenMultiBootPickerLib.h"
#include "../boards/generic-uefi-esp/omb_esp_backend.h"
#include "../boards/qualcomm-sdam-v2/omb_sdam_backend.h"

/* ---- Recorded event kinds (write-before-launch ordering checks) ---- */

enum {
    EV_CTRL_WRITE  = 1, /* OMBCv1 verified control write (RAM block write)   */
    EV_GUARD_WRITE = 2, /* SDAM verified cell write (flag or guard byte)     */
    EV_LAUNCH      = 3,
    EV_POWER_OFF   = 4,
    EV_REBOOT      = 5,
    EV_FASTBOOT    = 6
};

static unsigned g_events[24];
static unsigned g_event_count;

static void ev_record(unsigned type)
{
    if (g_event_count < 24u) {
        g_events[g_event_count] = type;
    }
    g_event_count++;
}

/* Index of the first recorded event of `type`, or -1 when absent. */
static int ev_find(unsigned type)
{
    unsigned i;

    for (i = 0u; (i < g_event_count) && (i < 24u); i++) {
        if (g_events[i] == type) {
            return (int)i;
        }
    }
    return -1;
}

static void ev_reset(void)
{
    g_event_count = 0u;
}

/* ==================== ESP backend: RAM-disk transport ==================== */

#define ESP_RAM_SECTORS   8u
#define ESP_SECTOR_SIZE   512u
#define ESP_CONTROL_LBA   2u

struct esp_ram_disk {
    uint8_t  data[ESP_RAM_SECTORS][ESP_SECTOR_SIZE];
    int      fail_read;      /* every read_blocks fails            */
    int      fail_write;     /* every write_blocks fails           */
    int      tamper_next;    /* next read flips one byte once      */
    unsigned reads;
    unsigned writes;
};

static struct esp_ram_disk g_esp_ram;

static int esp_ram_read_blocks(void *ctx, uint64_t lba, uint8_t *buf, uint32_t count)
{
    struct esp_ram_disk *d = (struct esp_ram_disk *)ctx;
    uint32_t             i;

    d->reads++;
    if (d->fail_read) {
        return -1;
    }
    if ((lba + (uint64_t)count) > (uint64_t)ESP_RAM_SECTORS) {
        return -1;
    }
    for (i = 0u; i < count; i++) {
        memcpy(buf + ((size_t)i * ESP_SECTOR_SIZE), d->data[lba + i], ESP_SECTOR_SIZE);
    }
    if (d->tamper_next && (lba == ESP_CONTROL_LBA)) {
        buf[7] ^= 0x20u; /* the read-back lies exactly once */
        d->tamper_next = 0;
    }
    return 0;
}

static int esp_ram_write_blocks(void *ctx, uint64_t lba,
                                const uint8_t *buf, uint32_t count)
{
    struct esp_ram_disk *d = (struct esp_ram_disk *)ctx;
    uint32_t             i;

    d->writes++;
    if (d->fail_write) {
        return -1;
    }
    if ((lba + (uint64_t)count) > (uint64_t)ESP_RAM_SECTORS) {
        return -1;
    }
    for (i = 0u; i < count; i++) {
        memcpy(d->data[lba + i], buf + ((size_t)i * ESP_SECTOR_SIZE), ESP_SECTOR_SIZE);
    }
    ev_record(EV_CTRL_WRITE);
    return 0;
}

/* ---- ESP platform probe: records every power/launch/log delegation ---- */

struct esp_probe {
    unsigned battery_mv;           /* injected voltage (0 = unknown)       */
    int      usb_present;          /* injected VBUS detection              */
    int      power_off_calls;
    int      reboot_calls;
    int      fastboot_calls;
    int      launch_calls;
    const struct omb_entry *launched[8];
    int      launch_fail_next;     /* next launch() returns -1             */
    unsigned log_calls;
    char     last_log[96];
};

static struct esp_probe g_esp_probe;

static unsigned esp_probe_battery_mv(void *ctx)
{
    return ((struct esp_probe *)ctx)->battery_mv;
}

static int esp_probe_usb_present(void *ctx)
{
    return ((struct esp_probe *)ctx)->usb_present;
}

static void esp_probe_power_off(void *ctx)
{
    struct esp_probe *p = (struct esp_probe *)ctx;

    p->power_off_calls++;
    ev_record(EV_POWER_OFF);
}

static void esp_probe_reboot(void *ctx)
{
    struct esp_probe *p = (struct esp_probe *)ctx;

    p->reboot_calls++;
    ev_record(EV_REBOOT);
}

static void esp_probe_fastboot(void *ctx)
{
    struct esp_probe *p = (struct esp_probe *)ctx;

    p->fastboot_calls++;
    ev_record(EV_FASTBOOT);
}

static int esp_probe_launch(void *ctx, const struct omb_entry *entry)
{
    struct esp_probe *p = (struct esp_probe *)ctx;

    p->launch_calls++;
    if (p->launch_calls <= 8) {
        p->launched[p->launch_calls - 1u] = entry;
    }
    ev_record(EV_LAUNCH);
    if (p->launch_fail_next) {
        p->launch_fail_next = 0;
        return -1; /* boot failure -> picker arms fallback */
    }
    return 0;
}

static void esp_probe_log(void *ctx, const char *msg)
{
    struct esp_probe *p = (struct esp_probe *)ctx;

    if (msg != 0) {
        snprintf(p->last_log, sizeof(p->last_log), "%s", msg);
    } else {
        p->last_log[0] = '\0';
    }
    p->log_calls++;
}

/* Full platform table: every hook installed (static storage duration). */
static const struct omb_esp_platform_ops g_esp_platform_full = {
    .ctx            = &g_esp_probe,
    .battery_mv     = esp_probe_battery_mv,
    .usb_present    = esp_probe_usb_present,
    .power_off      = esp_probe_power_off,
    .reboot         = esp_probe_reboot,
    .enter_fastboot = esp_probe_fastboot,
    .launch         = esp_probe_launch,
    .log            = esp_probe_log
};

/* Platform table WITHOUT launch (exercises the logged launch stub). */
static const struct omb_esp_platform_ops g_esp_platform_nolaunch = {
    .ctx          = &g_esp_probe,
    .battery_mv   = esp_probe_battery_mv,
    .usb_present  = esp_probe_usb_present,
    .power_off    = esp_probe_power_off,
    .reboot       = esp_probe_reboot,
    .launch       = NULL,
    .log          = esp_probe_log
};

/* SDAM platform table: same injected probe, static storage duration. */
static const struct omb_sdam_platform_ops g_sdam_platform_full = {
    .ctx            = &g_esp_probe,
    .battery_mv     = esp_probe_battery_mv,
    .usb_present    = esp_probe_usb_present,
    .power_off      = esp_probe_power_off,
    .reboot         = esp_probe_reboot,
    .enter_fastboot = esp_probe_fastboot,
    .launch         = esp_probe_launch,
    .log            = esp_probe_log
};

static struct omb_esp_io_ops g_esp_io = {
    .ctx          = &g_esp_ram,
    .read_blocks  = esp_ram_read_blocks,
    .write_blocks = esp_ram_write_blocks,
    .control_lba  = ESP_CONTROL_LBA
};

static struct omb_esp_ctx     g_esp_ctx;
static struct omb_esp_ctx     g_esp_ctx_nolaunch;
static struct omb_backend_ops g_esp_backend;

static void esp_setup(void)
{
    memset(&g_esp_ram, 0, sizeof(g_esp_ram));
    memset(&g_esp_probe, 0, sizeof(g_esp_probe));
    ev_reset();
    g_esp_probe.battery_mv  = 3950u; /* healthy: above the 3600 mV threshold */
    g_esp_probe.usb_present = 0;

    memset(&g_esp_ctx, 0, sizeof(g_esp_ctx));
    g_esp_ctx.io       = &g_esp_io;
    g_esp_ctx.platform = &g_esp_platform_full;
    memset(&g_esp_ctx_nolaunch, 0, sizeof(g_esp_ctx_nolaunch));
    g_esp_ctx_nolaunch.io       = &g_esp_io;
    g_esp_ctx_nolaunch.platform = &g_esp_platform_nolaunch;

    memset(&g_esp_backend, 0, sizeof(g_esp_backend));
    omb_esp_backend_fill_ops(&g_esp_backend, &g_esp_ctx);
}

/* =================== SDAM backend: RAM cell transport =================== */

struct sdam_ram_cells {
    uint8_t  cells[256];         /* one byte per SDAM offset 0x00..0xFF   */
    int      fail_read;          /* every read_cell fails                 */
    int      fail_write;         /* every write_cell fails                */
    int      tamper_next;        /* next read flips one bit once          */
    unsigned reads;
    unsigned writes;
};

static struct sdam_ram_cells g_sdam_ram;

static int sdam_ram_read_cell(void *ctx, unsigned offset, uint8_t *out)
{
    struct sdam_ram_cells *c = (struct sdam_ram_cells *)ctx;

    c->reads++;
    if (c->fail_read) {
        return -1;
    }
    *out = c->cells[offset & 0xFFu];
    if (c->tamper_next) {
        *out ^= 0x20u; /* the read-back lies exactly once */
        c->tamper_next = 0;
    }
    return 0;
}

static int sdam_ram_write_cell(void *ctx, unsigned offset, uint8_t value)
{
    struct sdam_ram_cells *c = (struct sdam_ram_cells *)ctx;

    c->writes++;
    if (c->fail_write) {
        return -1;
    }
    c->cells[offset & 0xFFu] = value;
    ev_record(EV_GUARD_WRITE);
    return 0;
}

static struct omb_sdam_cell_ops g_sdam_cells = {
    .ctx          = &g_sdam_ram,
    .read_cell    = sdam_ram_read_cell,
    .write_cell   = sdam_ram_write_cell,
    .flag_offset  = OMB_BOOTFLAG_DEFAULT_OFFSET, /* 0x49 */
    .guard_offset = OMB_GUARD_DEFAULT_OFFSET     /* 0x4A */
};

static struct omb_sdam_ctx     g_sdam_ctx;
static struct omb_backend_ops  g_sdam_backend;

static void sd_setup(void)
{
    memset(&g_sdam_ram, 0, sizeof(g_sdam_ram));
    memset(&g_esp_probe, 0, sizeof(g_esp_probe)); /* shared platform probe */
    ev_reset();
    g_esp_probe.battery_mv  = 4200u; /* healthy by default */
    g_esp_probe.usb_present = 0;

    memset(&g_sdam_ctx, 0, sizeof(g_sdam_ctx));
    g_sdam_ctx.cells    = &g_sdam_cells;
    g_sdam_ctx.platform = &g_sdam_platform_full;

    memset(&g_sdam_backend, 0, sizeof(g_sdam_backend));
    omb_sdam_backend_fill_ops(&g_sdam_backend, &g_sdam_ctx);
}

/* ==================== Shared picker harness (both backends) ============== */

/* ---- Mock UI: banner capture + draw_frame snapshots ---- */

struct mock_ui {
    unsigned   draw_count;
    unsigned   banner_count;
    char       banners[8][96]; /* last 8 banner strings, ring-buffered */
};

static struct mock_ui g_ui;

static void ui_draw_frame(void *ctx, const struct omb_picker_view *view)
{
    struct mock_ui *u = (struct mock_ui *)ctx;

    (void)view;
    u->draw_count++;
}

static void ui_banner(void *ctx, const char *msg)
{
    struct mock_ui *u = (struct mock_ui *)ctx;
    unsigned        slot = u->banner_count % 8u;

    if (msg != 0) {
        snprintf(u->banners[slot], 96, "%s", msg);
    } else {
        u->banners[slot][0] = '\0';
    }
    u->banner_count++;
}

static const char *ui_last_banner(const struct mock_ui *u)
{
    if (u->banner_count == 0u) {
        return "";
    }
    return u->banners[(u->banner_count - 1u) % 8u];
}

static const struct omb_ui_ops g_ui_ops = {
    .ctx        = &g_ui,
    .draw_frame = ui_draw_frame,
    .banner     = ui_banner
};

/* ---- Test manifest (generic ESP paths only) ---- */

static const struct omb_entry g_entries[] = {
    /* 0: macOS — persistent XNU, configured unguarded (strict one-shot). */
    { "macos", "macOS", OMB_ENTRY_XNU, OMB_ROLE_PRIMARY, true,
      "/EFI/OpenMultiBoot/Payloads/macos/macos.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    /* 1: Ubuntu — persistent Linux EFI stub, AUTO-guarded, rollback rescue. */
    { "ubuntu", "Ubuntu", OMB_ENTRY_LINUX, OMB_ROLE_PRIMARY, true,
      "/EFI/OpenMultiBoot/Payloads/ubuntu/ubuntu.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, "rescue" },
    /* 2: rescue — enabled, persistent Linux ROLLBACK payload. */
    { "rescue", "Rescue", OMB_ENTRY_LINUX, OMB_ROLE_ROLLBACK, true,
      "/EFI/OpenMultiBoot/Payloads/rescue/rescue.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, 0 },
    /* 3: android — one-shot ACTION entry (write once + reboot). */
    { "android", "Android", OMB_ENTRY_ACTION, OMB_ROLE_PRIMARY, true,
      0, 0, 0, 0, 0,
      OMB_ACTION_ANDROID, false, OMB_GUARD_AUTO, 0 },
    /* 4: win — Windows: unguarded strict one-shot. */
    { "win", "Windows", OMB_ENTRY_WINDOWS, OMB_ROLE_PRIMARY, true,
      "/EFI/Microsoft/Boot/bootmgfw.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    /* 5: maint — hidden from the main OS tiles. */
    { "maint", "Maintenance", OMB_ENTRY_LINUX, OMB_ROLE_MAINTENANCE, true,
      "/EFI/OpenMultiBoot/Payloads/maint/maint.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, 0 }
};

static const struct omb_manifest g_manifest = {
    OMB_MANIFEST_VERSION,
    { "macos", 5, OMB_PICKER_GRAPHICAL, false, 180u, 2u, 3600u },
    { OMB_BACKEND_ESP_FILE, 0x071u, 0x49u, 0x4Au, "EFI/OpenMultiBoot/ombc.bin" },
    g_entries,
    sizeof(g_entries) / sizeof(g_entries[0])
};

/* SDAM v2 field -> entry-id mapping. */
static const struct omb_sdam_mapping g_sdam_map = {
    { 0, "android", "macos", "ubuntu" },
    { "macos", "android", "ubuntu", 0 }
};

static struct omb_picker_session g_sess;

static void start_session(enum omb_ctrl_flavor flavor, int32_t countdown_sec)
{
    struct omb_picker_config cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest      = &g_manifest;
    cfg.flavor        = flavor;
    cfg.sdam          = (flavor == OMB_CTRL_FLAVOR_SDAM_V2) ? &g_sdam_map : 0;
    cfg.countdown_sec = countdown_sec;
    if (flavor == OMB_CTRL_FLAVOR_OMBC_V1) {
        assert(omb_picker_init(&g_sess, &cfg, &g_esp_backend, &g_ui_ops)
               == OMB_PICK_OK);
    } else {
        assert(omb_picker_init(&g_sess, &cfg, &g_sdam_backend, &g_ui_ops)
               == OMB_PICK_OK);
    }
}

static void ui_reset(void)
{
    memset(&g_ui, 0, sizeof(g_ui));
}

static const char *launched_id(unsigned i)
{
    if ((i >= (unsigned)g_esp_probe.launch_calls) || (i >= 8u)) {
        return 0;
    }
    return g_esp_probe.launched[i]->id;
}

/* ======================= ESP backend scenarios ========================== */

static void test_esp_fresh_baseline_read(void)
{
    struct ombc_v1_block blk;
    uint8_t              raw[OMBC_V1_SIZE];
    size_t               i;

    esp_setup(); /* fresh all-zero ESP region */
    memset(raw, 0xAAu, sizeof(raw));
    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_OK);
    for (i = 0u; i < OMBC_V1_SIZE; i++) {
        assert(raw[i] == 0u); /* fixed-offset read of the zeroed region */
    }
    /* The all-zero wire buffer decodes as the clean baseline block. */
    assert(ombc_v1_unpack(raw, &blk) == OMBC_OK);
    assert(blk.version == OMBC_V1_VERSION);
    assert(blk.once_id[0] == '\0');
    assert(blk.default_id[0] == '\0');
    assert(blk.guard_fail_count == 0u);
    assert(blk.flags == 0u);
    assert(g_esp_ctx.read_count == 1u);
    assert(g_esp_ctx.last_error == 0u);
    assert(omb_esp_backend_ops_template.control_read == omb_esp_control_read);
    assert(omb_esp_backend_ops_template.guard_read == 0); /* ESP flavor */
}

static void test_esp_pack_write_readback_roundtrip(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t              raw[OMBC_V1_SIZE];
    uint8_t              fresh[OMBC_V1_SIZE];
    size_t               i;

    esp_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "win") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);

    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_OK);
    /* Storage matches the wire buffer byte-for-byte at the fixed offset... */
    for (i = 0u; i < OMBC_V1_SIZE; i++) {
        assert(g_esp_ram.data[ESP_CONTROL_LBA][i] == raw[i]);
    }
    /* ...and the rest of the dedicated block stays zero padding. */
    for (i = OMBC_V1_SIZE; i < ESP_SECTOR_SIZE; i++) {
        assert(g_esp_ram.data[ESP_CONTROL_LBA][i] == 0u);
    }
    assert(g_esp_ram.writes == 1u);
    assert(g_esp_ctx.write_count == 1u);
    assert(g_esp_ctx.read_count == 1u); /* mandatory read-back of the write */

    memset(fresh, 0xAAu, sizeof(fresh));
    assert(omb_esp_control_read(&g_esp_ctx, fresh) == OMB_ESP_OK);
    assert(g_esp_ctx.read_count == 2u); /* read-back + explicit read */
    assert(memcmp(fresh, raw, OMBC_V1_SIZE) == 0);
    assert(ombc_v1_unpack(fresh, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "win") == 0);
    assert(strcmp(dec.default_id, "macos") == 0);
}

static void test_esp_set_once_consume_roundtrip(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t              raw[OMBC_V1_SIZE];
    uint32_t             gen0;
    char                 target[OMBC_V1_ID_MAX_BYTES + 1u];
    int                  mutated = 0;

    esp_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    gen0 = blk.generation;
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_OK);

    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_OK);
    assert(ombc_v1_unpack(raw, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "ubuntu") == 0);

    /* Atomic set-once consume in memory, then verified write-back. */
    assert(ombc_v1_consume_once(&dec, target, &mutated) == OMBC_OK);
    assert(mutated == 1);
    assert(strcmp(target, "ubuntu") == 0);
    assert(ombc_v1_pack(&dec, raw) == OMBC_OK);
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_OK);

    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_OK);
    assert(ombc_v1_unpack(raw, &dec) == OMBC_OK);
    assert(dec.once_id[0] == '\0');           /* one-shot consumed         */
    assert(dec.generation > gen0);            /* generation bumped         */
    assert(strcmp(dec.default_id, "macos") == 0); /* default survives      */
}

static void test_esp_verified_write_readback_mismatch(void)
{
    struct ombc_v1_block blk;
    uint8_t              raw[OMBC_V1_SIZE];

    esp_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);

    /* The read-back lies exactly once: verification must fail. */
    g_esp_ram.tamper_next = 1;
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_ERR_VERIFY);
    assert(g_esp_ctx.last_error == (unsigned)(-OMB_ESP_ERR_VERIFY));
    assert(g_esp_ctx.verify_fail_count == 1u);
    assert(strcmp(g_esp_probe.last_log, "esp: read-back verify mismatch") == 0);

    /* Next write verifies cleanly again (fault knob auto-disarmed). */
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_OK);
    assert(g_esp_ctx.last_error == 0u);
}

static void test_esp_write_io_error_propagates(void)
{
    struct ombc_v1_block blk;
    uint8_t              raw[OMBC_V1_SIZE];

    esp_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);

    g_esp_ram.fail_write = 1;
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_ERR_IO);
    assert(g_esp_ctx.last_error == (unsigned)(-OMB_ESP_ERR_IO));
    assert(strcmp(g_esp_probe.last_log, "esp: block write failed") == 0);

    g_esp_ram.fail_write = 0;
    assert(omb_esp_control_write_verified(&g_esp_ctx, raw) == OMB_ESP_OK);
}

static void test_esp_read_io_error_control_read_fails(void)
{
    uint8_t raw[OMBC_V1_SIZE];

    esp_setup();
    g_esp_ram.fail_read = 1;
    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_ERR_IO);
    assert(g_esp_ctx.last_error == (unsigned)(-OMB_ESP_ERR_IO));

    g_esp_ram.fail_read = 0;
    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_OK);
}

static void test_esp_corrupt_region_unpack_fails(void)
{
    struct ombc_v1_block blk;
    uint8_t              raw[OMBC_V1_SIZE];
    int                  rc;
    size_t               i;

    esp_setup();
    for (i = 0u; i < ESP_SECTOR_SIZE; i++) {
        g_esp_ram.data[ESP_CONTROL_LBA][i] = 0x41u; /* foreign garbage */
    }
    /* Raw pass-through: the read still succeeds; the picker's unpack fails. */
    assert(omb_esp_control_read(&g_esp_ctx, raw) == OMB_ESP_OK);
    rc = ombc_v1_unpack(raw, &blk);
    assert(rc != OMBC_OK);
    assert((rc == OMBC_ERR_MAGIC) || (rc == OMBC_ERR_VERSION) ||
           (rc == OMBC_ERR_CRC));
}

static void test_esp_platform_hook_delegation(void)
{
    esp_setup();
    g_esp_probe.battery_mv  = 3900u;
    g_esp_probe.usb_present = 1;

    assert(omb_esp_battery_mv(&g_esp_ctx) == 3900u);
    assert(omb_esp_usb_present(&g_esp_ctx) == 1);

    omb_esp_power_off(&g_esp_ctx);
    omb_esp_reboot(&g_esp_ctx);
    omb_esp_enter_fastboot(&g_esp_ctx);
    assert(g_esp_probe.power_off_calls == 1);
    assert(g_esp_probe.reboot_calls == 1);
    assert(g_esp_probe.fastboot_calls == 1);

    assert(omb_esp_launch(&g_esp_ctx, &g_entries[0]) == 0);
    assert(g_esp_probe.launch_calls == 1);
    assert(g_esp_probe.launched[0] == &g_entries[0]);

    /* launch failure reporting (picker fallback arming). */
    g_esp_probe.launch_fail_next = 1;
    assert(omb_esp_launch(&g_esp_ctx, &g_entries[1]) == -1);

    /* Missing launch hook: logged stub reports boot failure. */
    assert(omb_esp_launch(&g_esp_ctx_nolaunch, &g_entries[0]) == -1);
    assert(g_esp_probe.launch_calls == 2); /* NULL hook never called */
    assert(strcmp(g_esp_probe.last_log, "esp: launch hook not installed") == 0);
    assert(g_esp_probe.log_calls >= 1u);

    /* NULL platform entirely: sensors report unknown, actions are no-ops. */
    {
        struct omb_esp_ctx bare;

        memset(&bare, 0, sizeof(bare));
        bare.io = &g_esp_io;
        assert(omb_esp_battery_mv(&bare) == 0u);
        assert(omb_esp_usb_present(&bare) == 0);
        omb_esp_power_off(&bare);
        omb_esp_reboot(&bare);
        assert(g_esp_probe.power_off_calls == 1); /* unchanged: no-op */
    }
}

static void test_esp_picker_one_shot_consume_roundtrip(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t              raw[OMBC_V1_SIZE];
    uint32_t             gen0;
    unsigned             writes_after_init;
    int                  w, l;

    esp_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_esp_ram.data[ESP_CONTROL_LBA], raw, OMBC_V1_SIZE);
    gen0 = blk.generation;

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5);

    /* ONE_SHOT consumed during init: the cleared cell is written back
     * FIRST, verified through the real ESP backend transport. */
    assert(g_esp_ram.writes == 1u);
    assert(ombc_v1_unpack(g_esp_ram.data[ESP_CONTROL_LBA], &dec) == OMBC_OK);
    assert(dec.once_id[0] == '\0');
    assert(dec.generation > gen0);
    assert(strcmp(dec.default_id, "macos") == 0);
    assert(omb_picker_effective_next(&g_sess) == &g_entries[1]);

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_esp_probe.launch_calls == 1u);
    assert(strcmp(launched_id(0u), "ubuntu") == 0);
    w = ev_find(EV_CTRL_WRITE);
    l = ev_find(EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l)); /* consume write before launch */

    /* Fresh session over the SAME (now cleared) region: the manifest
     * default boots without touching the ESP storage at all. */
    ui_reset();
    writes_after_init = g_esp_ram.writes;
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5);
    assert(g_esp_ram.writes == writes_after_init);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(1u), "macos") == 0);
    assert(g_esp_ram.writes == writes_after_init);
}

static void test_esp_picker_corrupt_cell_refuses_writes(void)
{
    size_t i;

    esp_setup();
    for (i = 0u; i < ESP_SECTOR_SIZE; i++) {
        g_esp_ram.data[ESP_CONTROL_LBA][i] = 0x41u;
    }

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "corrupt") != 0);
    assert(g_sess.control_refused == 1);
    assert(omb_picker_set_next(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(0u), "macos") == 0); /* manifest default */
    /* Whole session: the corrupt region is NEVER written back. */
    assert(g_esp_ram.writes == 0u);
    for (i = 0u; i < ESP_SECTOR_SIZE; i++) {
        assert(g_esp_ram.data[ESP_CONTROL_LBA][i] == 0x41u);
    }
}

static void test_esp_picker_io_error_refuses_cell(void)
{
    esp_setup();
    g_esp_ram.fail_read = 1; /* control region unreadable */

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "control unavailable") != 0);
    assert(g_sess.control_refused == 1);
    assert(omb_picker_set_default(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(0u), "macos") == 0); /* manifest default */
    assert(g_esp_ram.writes == 0u); /* refused: never written */
}

/* ======================= SDAM backend scenarios ========================= */

static void test_sdam_clean_baseline_read(void)
{
    uint8_t flag = 0xFFu;
    uint8_t guard = 0xFFu;

    sd_setup(); /* fresh all-zero cells */
    assert(omb_sdam_guard_read(&g_sdam_ctx, &flag, &guard) == OMB_SDAM_OK);
    assert(flag == 0x00u); /* canonical clean flag */
    assert(guard == 0x00u); /* clean guard */
    assert(g_sdam_ram.reads == 2u); /* one byte each at 0x49 and 0x4A */
    assert(g_sdam_ctx.last_error == 0u);
    assert(omb_sdam_backend_ops_template.control_read == 0); /* SDAM flavor */
    assert(omb_sdam_backend_ops_template.guard_read == omb_sdam_guard_read);
}

static void test_sdam_flag_apply_roundtrip(void)
{
    unsigned new_flag  = 0u;
    unsigned once_f    = 99u;
    unsigned def_f     = 99u;
    uint8_t  back      = 0u;

    sd_setup();

    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_ONCE_UBUNTU, &new_flag)
           == OMB_SDAM_OK);
    assert(new_flag == 0xE3u); /* ONCE=UBUNTU, DEFAULT=MACOS */
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0xE3u);
    assert(sdam_ram_read_cell(&g_sdam_ram, OMB_BOOTFLAG_DEFAULT_OFFSET, &back) == 0);
    assert(back == 0xE3u); /* read-back proves the verified write */
    assert(omb_bootflag_decode(new_flag, &once_f, &def_f) == 0);
    assert(once_f == (unsigned)OMB_ONCE_UBUNTU);
    assert(def_f == (unsigned)OMB_DEF_MACOS);

    /* A DEFAULT request preserves any pending ONCE field (v2 semantics). */
    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_DEFAULT_UBUNTU, &new_flag)
           == OMB_SDAM_OK);
    assert(new_flag == 0xEBu); /* ONCE=UBUNTU, DEFAULT=UBUNTU */
    assert(omb_bootflag_decode(new_flag, &once_f, &def_f) == 0);
    assert(once_f == (unsigned)OMB_ONCE_UBUNTU);
    assert(def_f == (unsigned)OMB_DEF_UBUNTU);

    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_ONCE_ANDROID, &new_flag)
           == OMB_SDAM_OK);
    assert(new_flag == 0xE9u); /* ONCE=ANDROID, DEFAULT=UBUNTU */
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0xE9u);
    assert(omb_bootflag_decode(new_flag, &once_f, &def_f) == 0);
    assert(once_f == (unsigned)OMB_ONCE_ANDROID);
    assert(def_f == (unsigned)OMB_DEF_UBUNTU);

    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_RESET, &new_flag)
           == OMB_SDAM_OK);
    assert(new_flag == 0x00u); /* canonical clean state */
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0x00u);
    /* Every write above was atomic with read-back verification. */
    assert(g_sdam_ctx.verify_fail_count == 0u);
}

static void test_sdam_flag_apply_foreign_refused(void)
{
    unsigned new_flag = 99u;

    sd_setup();
    g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] = 0x13u; /* foreign byte */

    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_ONCE_UBUNTU, &new_flag)
           == OMB_SDAM_ERR_APPLY);
    assert(g_sdam_ram.writes == 0u);        /* foreign: never written */
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0x13u);
    assert(g_sdam_ctx.last_error == (unsigned)(-OMB_SDAM_ERR_APPLY));
}

static void test_sdam_reserved_windows_requests_refused(void)
{
    unsigned new_flag = 99u;

    sd_setup(); /* clean baseline flag 0x00 */

    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_ONCE_WINDOWS, &new_flag)
           == OMB_SDAM_ERR_APPLY);
    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_DEFAULT_WINDOWS, &new_flag)
           == OMB_SDAM_ERR_APPLY);
    assert(g_sdam_ram.writes == 0u);
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0x00u);
}

static void test_sdam_foreign_guard_refuses_flag_write(void)
{
    unsigned new_flag = 99u;

    sd_setup();
    g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] = 0x00u; /* owned flag */
    g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET]    = 0x77u; /* foreign guard */

    /* The (flag, guard) pair write would rewrite the foreign guard byte,
     * so the WHOLE write is refused (Spec 02 "never write foreign"). */
    assert(omb_sdam_flag_apply(&g_sdam_ctx, OMB_REQ_DEFAULT_UBUNTU, &new_flag)
           == OMB_SDAM_ERR_GUARD_FOREIGN);
    assert(g_sdam_ram.writes == 0u);
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0x00u);
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x77u);
}

static void test_sdam_guard_write_readback_verified(void)
{
    sd_setup();

    /* Both cells written and read back exactly. */
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE8u, 0x51u)
           == OMB_SDAM_OK);
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0xE8u);
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x51u);
    assert(g_sdam_ram.writes == 2u); /* flag + guard, each verified */
    assert(g_sdam_ctx.write_count == 2u);
    assert(g_sdam_ctx.last_error == 0u);

    /* A lying read-back on the flag cell must fail verification and abort
     * before the guard cell is touched. */
    g_sdam_ram.tamper_next = 1;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE9u, 0x56u)
           == OMB_SDAM_ERR_VERIFY);
    assert(g_sdam_ctx.verify_fail_count == 1u);
    assert(g_sdam_ctx.last_error == (unsigned)(-OMB_SDAM_ERR_VERIFY));
    assert(strcmp(g_esp_probe.last_log, "sdam: read-back verify mismatch") == 0);
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x51u); /* untouched */

    /* I/O failure on the transport propagates. */
    g_sdam_ram.fail_write = 1;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE9u, 0x56u)
           == OMB_SDAM_ERR_IO);
    assert(g_sdam_ctx.last_error == (unsigned)(-OMB_SDAM_ERR_IO));
    g_sdam_ram.fail_write = 0;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE9u, 0x56u)
           == OMB_SDAM_OK);
}

static void test_sdam_guard_step_escalation_chain(void)
{
    struct omb_guard_decision d;

    sd_setup(); /* clean guard 0x00, battery healthy, no USB */

    /* Step 1: clean baseline arms the primary boot (0x00 -> 0x51). */
    assert(omb_sdam_guard_step(&g_sdam_ctx, 0, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_NORMAL);
    assert(d.write_byte == 1);
    assert(d.next_byte == omb_guard_encode(1u, 0u)); /* 0x51 */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x51u);

    /* Step 2: failure #1 with a verified rollback -> 0x51 -> 0x56. */
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_ROLLBACK);
    assert(d.prev_count == 1u);
    assert(d.next_byte == omb_guard_encode(2u, OMB_GUARD_FLAG_ROLLBACK)); /* 0x56 */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x56u);

    /* Step 3: failure #2, USB absent -> halt SHUTDOWN with 0x58 so the
     * next manual power-on is not locked out. */
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_HALT_SHUTDOWN);
    assert(d.next_byte == omb_guard_encode(0u, OMB_GUARD_FLAG_LAST_FAIL)); /* 0x58 */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x58u);
    assert(omb_guard_count(0x58u) == 0u);
    assert((omb_guard_flags(0x58u) & OMB_GUARD_FLAG_LAST_FAIL) != 0u);

    /* Manual power-on again: 0x58 re-arms 0x51, never a permanent lockout. */
    assert(omb_sdam_guard_step(&g_sdam_ctx, 0, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_NORMAL);
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x51u);

    /* Guard steps NEVER touch the boot flag cell. */
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0x00u);
}

static void test_sdam_guard_step_low_battery_override(void)
{
    struct omb_guard_decision d;

    /* Tripped state: count=2 + USING_ROLLBACK (0x56), USB connected. */
    sd_setup();
    g_esp_probe.usb_present = 1;
    g_esp_probe.battery_mv  = 4200u;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE8u, 0x56u) == OMB_SDAM_OK);
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_HALT_FASTBOOT); /* USB + healthy: fastboot halt */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x58u);

    /* Low battery (< 3600 mV) overrides USB: forced clean shutdown. */
    sd_setup();
    g_esp_probe.usb_present = 1;
    g_esp_probe.battery_mv  = 3400u;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE8u, 0x56u) == OMB_SDAM_OK);
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_HALT_SHUTDOWN);
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x58u);

    /* Unknown voltage (0 mV) is treated as "not low": USB branch wins. */
    sd_setup();
    g_esp_probe.usb_present = 1;
    g_esp_probe.battery_mv  = 0u;
    assert(omb_sdam_guard_write_verified(&g_sdam_ctx, 0xE8u, 0x56u) == OMB_SDAM_OK);
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_HALT_FASTBOOT);
}

static void test_sdam_guard_step_foreign_bypass(void)
{
    struct omb_guard_decision d;

    sd_setup();
    g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] = 0x00u; /* owned flag */
    g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET]    = 0x01u; /* foreign guard */

    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_OK);
    assert(d.action == OMB_BG_FOREIGN_BYPASS);
    assert(d.write_byte == 0);           /* foreign: never written */
    assert(g_sdam_ram.writes == 0u);     /* zero cell writes total */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x01u);

    /* Transport failure still propagates as an error, not a bypass. */
    g_sdam_ram.fail_read = 1;
    assert(omb_sdam_guard_step(&g_sdam_ctx, 1, &d) == OMB_SDAM_ERR_IO);
    assert(strcmp(g_esp_probe.last_log, "sdam: cell read failed") == 0);
}

static void test_sdam_picker_escalation_chain(void)
{
    int w, l;

    /* DEFAULT=UBUNTU flag byte (0xE8), clean guard: auto-boot ubuntu. */
    sd_setup();
    g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] = 0xE8u;
    g_esp_probe.usb_present = 1;
    g_esp_probe.battery_mv  = 4200u;

    /* ---- Session 1: first fail commits 0x51 BEFORE the launch. ---- */
    g_esp_probe.launch_fail_next = 1;
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_FAILED);
    assert(g_esp_probe.launch_calls == 1u);
    assert(strcmp(launched_id(0u), "ubuntu") == 0);
    w = ev_find(EV_GUARD_WRITE);
    l = ev_find(EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l)); /* guard commit before launch */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET] == 0x51u);
    assert(g_sdam_ram.cells[OMB_BOOTFLAG_DEFAULT_OFFSET] == 0xE8u); /* kept */

    /* ---- Session 2: escalation to rollback rescue commits 0x56 first. ---- */
    ev_reset();
    memset(&g_ui, 0, sizeof(g_ui));
    g_esp_probe.launch_fail_next = 1;
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_FAILED);
    assert(g_esp_probe.launch_calls == 2u); /* probe counters accumulate */
    assert(strcmp(launched_id(1u), "rescue") == 0); /* rollback wins */
    w = ev_find(EV_GUARD_WRITE);
    l = ev_find(EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l));
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET]
           == omb_guard_encode(2u, OMB_GUARD_FLAG_ROLLBACK)); /* 0x56 */

    /* ---- Session 3: third trip halts to fastboot, NEVER launches. ---- */
    ev_reset();
    memset(&g_ui, 0, sizeof(g_ui));
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_REBOOT_TO_FASTBOOT);
    assert(g_esp_probe.fastboot_calls == 1);
    assert(g_esp_probe.launch_calls == 2u); /* no launch this session */
    assert(ev_find(EV_LAUNCH) == -1);
    w = ev_find(EV_GUARD_WRITE);
    l = ev_find(EV_FASTBOOT);
    assert((w >= 0) && (l >= 0) && (w < l)); /* 0x58 committed before halt */
    assert(g_sdam_ram.cells[OMB_GUARD_DEFAULT_OFFSET]
           == omb_guard_encode(0u, OMB_GUARD_FLAG_LAST_FAIL)); /* 0x58 */
    assert(omb_picker_poll(&g_sess, 123456u) == OMB_PR_REBOOT_TO_FASTBOOT);

    /* Backend diagnostics stayed clean the whole chain. */
    assert(g_sdam_ctx.verify_fail_count == 0u);
    assert(g_sdam_ctx.last_error == 0u);
}

/* ============================ Runner ==================================== */

static unsigned g_pass_count;

static void run_case(const char *name, void (*fn)(void))
{
    fn();
    g_pass_count++;
    printf("PASS [%u]: %s\n", g_pass_count, name);
}

int main(void)
{
    assert(omb_manifest_validate(&g_manifest) == OMB_MERR_OK);

    run_case("esp_fresh_baseline_read", test_esp_fresh_baseline_read);
    run_case("esp_pack_write_readback_roundtrip",
             test_esp_pack_write_readback_roundtrip);
    run_case("esp_set_once_consume_roundtrip",
             test_esp_set_once_consume_roundtrip);
    run_case("esp_verified_write_readback_mismatch",
             test_esp_verified_write_readback_mismatch);
    run_case("esp_write_io_error_propagates",
             test_esp_write_io_error_propagates);
    run_case("esp_read_io_error_control_read_fails",
             test_esp_read_io_error_control_read_fails);
    run_case("esp_corrupt_region_unpack_fails",
             test_esp_corrupt_region_unpack_fails);
    run_case("esp_platform_hook_delegation", test_esp_platform_hook_delegation);
    run_case("esp_picker_one_shot_consume_roundtrip",
             test_esp_picker_one_shot_consume_roundtrip);
    run_case("esp_picker_corrupt_cell_refuses_writes",
             test_esp_picker_corrupt_cell_refuses_writes);
    run_case("esp_picker_io_error_refuses_cell",
             test_esp_picker_io_error_refuses_cell);

    run_case("sdam_clean_baseline_read", test_sdam_clean_baseline_read);
    run_case("sdam_flag_apply_roundtrip", test_sdam_flag_apply_roundtrip);
    run_case("sdam_flag_apply_foreign_refused",
             test_sdam_flag_apply_foreign_refused);
    run_case("sdam_reserved_windows_requests_refused",
             test_sdam_reserved_windows_requests_refused);
    run_case("sdam_foreign_guard_refuses_flag_write",
             test_sdam_foreign_guard_refuses_flag_write);
    run_case("sdam_guard_write_readback_verified",
             test_sdam_guard_write_readback_verified);
    run_case("sdam_guard_step_escalation_chain",
             test_sdam_guard_step_escalation_chain);
    run_case("sdam_guard_step_low_battery_override",
             test_sdam_guard_step_low_battery_override);
    run_case("sdam_guard_step_foreign_bypass", test_sdam_guard_step_foreign_bypass);
    run_case("sdam_picker_escalation_chain", test_sdam_picker_escalation_chain);

    printf("ALL TESTS PASSED (%u)\n", g_pass_count);
    return 0;
}
