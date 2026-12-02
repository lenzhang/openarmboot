/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Picker State-Machine Host Conformance Suite (Phase 3 / v0.6.0).
 *
 * Exercises OpenMultiBootPickerLib (Spec 01/02/03 picker semantics) against
 * mock OMB_BACKEND_OPS / OMB_UI_OPS vtables with full call-order recording.
 * Fully deterministic: every clock reading is injected through
 * omb_picker_poll(now_ms) / omb_picker_feed(now_ms); no sleeps, no threads.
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

/* ---- Recorded event kinds (write-before-launch ordering checks) ---- */

enum {
    EV_CTRL_WRITE  = 1, /* OMBCv1 control_write_verified (incl. guard commits) */
    EV_GUARD_WRITE = 2, /* SDAM guard_write_verified (flag byte or guard byte) */
    EV_LAUNCH      = 3,
    EV_POWER_OFF   = 4,
    EV_REBOOT      = 5,
    EV_FASTBOOT    = 6
};

/* ---- Shared in-memory backend mock (both control flavors) ---- */

struct mock_backend {
    uint8_t  raw[OMBC_V1_SIZE];       /* OMBCv1 64-byte storage */
    uint8_t  flag_byte;               /* SDAM v2 flag byte mirror */
    uint8_t  guard_byte;              /* SDAM v2 guard byte mirror */
    int      read_mode;               /* 0=raw, 1=corrupt (0x41 fill), 2=I/O err */
    int      sdam_read_fail;          /* guard_read returns -1 */
    unsigned control_read_calls;
    unsigned control_write_calls;
    unsigned guard_read_calls;
    unsigned guard_write_calls;
    unsigned launch_calls;
    const struct omb_entry *launched[8]; /* launched entry pointers, in order */
    unsigned events[24];
    unsigned event_count;
    int      launch_fail_next;        /* next launch() returns -1 (boot failure) */
    int      control_write_fail_next; /* next control write fails (readback err) */
    int      power_off_called;
    int      reboot_called;
    int      fastboot_called;
    unsigned battery_mv;              /* injected battery voltage (0 = unknown) */
    int      usb_present;             /* injected USB detection */
};

static void mb_ev(struct mock_backend *m, unsigned type)
{
    if (m->event_count < (sizeof(m->events) / sizeof(m->events[0]))) {
        m->events[m->event_count] = type;
    }
    m->event_count++;
}

/* Index of the first recorded event of `type`, or -1 when absent. */
static int mb_find_event(const struct mock_backend *m, unsigned type)
{
    unsigned i;
    for (i = 0u; (i < m->event_count) && (i < 24u); i++) {
        if (m->events[i] == type) {
            return (int)i;
        }
    }
    return -1;
}

/* Reset counters/event log but keep the raw storage (cross-session chain). */
static void mb_reset_log(struct mock_backend *m)
{
    uint8_t  raw[OMBC_V1_SIZE];
    uint8_t  fb = m->flag_byte, gb = m->guard_byte;
    unsigned batt = m->battery_mv;
    int      usb = m->usb_present;

    memcpy(raw, m->raw, sizeof(raw));
    memset(m, 0, sizeof(*m));
    memcpy(m->raw, raw, sizeof(raw));
    m->flag_byte  = fb;
    m->guard_byte = gb;
    m->battery_mv = batt;
    m->usb_present = usb;
}

/* ---- Mock backend hook implementations ---- */

static int mb_control_read(void *ctx, uint8_t raw[OMBC_V1_SIZE])
{
    struct mock_backend *m = (struct mock_backend *)ctx;
    size_t i;

    m->control_read_calls++;
    if (m->read_mode == 2) {
        return -1; /* I/O error: control cell missing */
    }
    if (m->read_mode == 1) {
        for (i = 0u; i < OMBC_V1_SIZE; i++) {
            raw[i] = 0x41u; /* foreign garbage: magic/CRC must fail */
        }
        return 0;
    }
    memcpy(raw, m->raw, OMBC_V1_SIZE);
    return 0;
}

static int mb_control_write_verified(void *ctx, const uint8_t raw[OMBC_V1_SIZE])
{
    struct mock_backend *m = (struct mock_backend *)ctx;

    m->control_write_calls++;
    if (m->control_write_fail_next) {
        m->control_write_fail_next = 0; /* fails exactly this one write */
        return -1; /* read-back verification failure: storage stays untouched */
    }
    memcpy(m->raw, raw, OMBC_V1_SIZE);
    mb_ev(m, EV_CTRL_WRITE);
    return 0;
}

static int mb_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte)
{
    struct mock_backend *m = (struct mock_backend *)ctx;

    m->guard_read_calls++;
    if (m->sdam_read_fail) {
        return -1;
    }
    *flag_byte  = m->flag_byte;
    *guard_byte = m->guard_byte;
    return 0;
}

static int mb_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte)
{
    struct mock_backend *m = (struct mock_backend *)ctx;

    m->guard_write_calls++;
    m->flag_byte  = flag_byte;  /* storage reflects the verified write */
    m->guard_byte = guard_byte;
    mb_ev(m, EV_GUARD_WRITE);
    return 0;
}

static unsigned mb_battery_mv(void *ctx)
{
    return ((struct mock_backend *)ctx)->battery_mv;
}

static int mb_usb_present(void *ctx)
{
    return ((struct mock_backend *)ctx)->usb_present;
}

static void mb_power_off(void *ctx)
{
    struct mock_backend *m = (struct mock_backend *)ctx;
    m->power_off_called++;
    mb_ev(m, EV_POWER_OFF);
}

static void mb_reboot(void *ctx)
{
    struct mock_backend *m = (struct mock_backend *)ctx;
    m->reboot_called++;
    mb_ev(m, EV_REBOOT);
}

static void mb_enter_fastboot(void *ctx)
{
    struct mock_backend *m = (struct mock_backend *)ctx;
    m->fastboot_called++;
    mb_ev(m, EV_FASTBOOT);
}

static int mb_launch(void *ctx, const struct omb_entry *entry)
{
    struct mock_backend *m = (struct mock_backend *)ctx;

    m->launch_calls++;
    if (m->launch_calls <= 8u) {
        m->launched[m->launch_calls - 1u] = entry;
    }
    mb_ev(m, EV_LAUNCH);
    if (m->launch_fail_next) {
        m->launch_fail_next = 0;
        return -1; /* report boot failure -> picker arms fallback */
    }
    return 0;
}

static struct omb_backend_ops g_backend_ops = {
    .ctx                    = NULL, /* set per scenario to &g_store */
    .control_read           = mb_control_read,
    .control_write_verified = mb_control_write_verified,
    .guard_read             = mb_guard_read,
    .guard_write_verified   = mb_guard_write_verified,
    .battery_mv             = mb_battery_mv,
    .usb_present            = mb_usb_present,
    .power_off              = mb_power_off,
    .reboot                 = mb_reboot,
    .enter_fastboot         = mb_enter_fastboot,
    .launch                 = mb_launch,
    .payload_available      = NULL  /* trust the manifest */
};

/* ---- Mock UI: banner capture + draw_frame focus/countdown snapshots ---- */

struct mock_ui {
    unsigned draw_count;
    int      draw_focus[16];
    int      draw_countdown[16];
    unsigned banner_count;
    char     banners[8][96]; /* last 8 banner strings, ring-buffered */
};

static void ui_draw_frame(void *ctx, const struct omb_picker_view *view)
{
    struct mock_ui *u = (struct mock_ui *)ctx;

    if (u->draw_count < 16u) {
        u->draw_focus[u->draw_count]    = (int)view->focus;
        u->draw_countdown[u->draw_count] = view->countdown_left_s;
    }
    u->draw_count++;
}

static void ui_banner(void *ctx, const char *msg)
{
    struct mock_ui *u = (struct mock_ui *)ctx;
    unsigned slot = u->banner_count % 8u;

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

/* ---- Shared mock storage + UI + single session under test ---- */

static struct mock_backend g_store;
static struct mock_ui      g_ui;
static struct omb_picker_session g_sess;

static const struct omb_ui_ops g_ui_ops = {
    .ctx        = &g_ui, /* static: never moved after init (header contract) */
    .draw_frame = ui_draw_frame,
    .banner     = ui_banner
};

/* ---- Test manifests (generic ESP paths only) ---- */

static const struct omb_entry g_entries[] = {
    /* 0: macOS — persistent XNU; configured unguarded (strict one-shot family). */
    { "macos", "macOS", OMB_ENTRY_XNU, OMB_ROLE_PRIMARY, true,
      "/EFI/OpenMultiBoot/Payloads/macos/macos.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    /* 1: Ubuntu — persistent Linux EFI stub, AUTO-guarded, rollback "rescue". */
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
    /* 4: win — Windows: unguarded, strict one-shot, never a persistent default. */
    { "win", "Windows", OMB_ENTRY_WINDOWS, OMB_ROLE_PRIMARY, true,
      "/EFI/Microsoft/Boot/bootmgfw.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    /* 5: maint — maintenance Linux (hidden from the main OS tile menu). */
    { "maint", "Maintenance", OMB_ENTRY_LINUX, OMB_ROLE_MAINTENANCE, true,
      "/EFI/OpenMultiBoot/Payloads/maint/maint.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, 0 }
};

static const struct omb_manifest g_manifest = {
    OMB_MANIFEST_VERSION,
    { "macos", 10, OMB_PICKER_GRAPHICAL, false, 180u, 2u, 3600u },
    { OMB_BACKEND_UEFI_NVRAM, 0x071u, 0x49u, 0x4Au, 0 },
    g_entries,
    sizeof(g_entries) / sizeof(g_entries[0])
};

/* Manifest variant whose boot.default ("macos") is NOT the first enabled
 * main-menu entry (android comes first): pins the manifest-default fallback
 * when the control mirror carries no usable default. */
static const struct omb_entry g_entries_alt[] = {
    { "android", "Android", OMB_ENTRY_ACTION, OMB_ROLE_PRIMARY, true,
      0, 0, 0, 0, 0,
      OMB_ACTION_ANDROID, false, OMB_GUARD_AUTO, 0 },
    { "ubuntu", "Ubuntu", OMB_ENTRY_LINUX, OMB_ROLE_PRIMARY, true,
      "/EFI/OpenMultiBoot/Payloads/ubuntu/ubuntu.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, "rescue" },
    { "rescue", "Rescue", OMB_ENTRY_LINUX, OMB_ROLE_ROLLBACK, true,
      "/EFI/OpenMultiBoot/Payloads/rescue/rescue.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, 0 },
    { "macos", "macOS", OMB_ENTRY_XNU, OMB_ROLE_PRIMARY, true,
      "/EFI/OpenMultiBoot/Payloads/macos/macos.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    { "win", "Windows", OMB_ENTRY_WINDOWS, OMB_ROLE_PRIMARY, true,
      "/EFI/Microsoft/Boot/bootmgfw.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_NEVER, 0 },
    { "maint", "Maintenance", OMB_ENTRY_LINUX, OMB_ROLE_MAINTENANCE, true,
      "/EFI/OpenMultiBoot/Payloads/maint/maint.efi", 0, 0, 0, 0,
      OMB_ACTION_NONE, true, OMB_GUARD_AUTO, 0 }
};

static const struct omb_manifest g_manifest_alt = {
    OMB_MANIFEST_VERSION,
    { "macos", 10, OMB_PICKER_GRAPHICAL, false, 180u, 2u, 3600u },
    { OMB_BACKEND_UEFI_NVRAM, 0x071u, 0x49u, 0x4Au, 0 },
    g_entries_alt,
    sizeof(g_entries_alt) / sizeof(g_entries_alt[0])
};

/* SDAM v2 field -> entry-id mapping (once indexed by enum omb_once_field). */
static const struct omb_sdam_mapping g_sdam_map = {
    { 0, "android", "macos", "ubuntu" },
    { "macos", "android", "ubuntu", 0 }
};

static void session_setup(void)
{
    memset(&g_store, 0, sizeof(g_store));
    memset(&g_ui, 0, sizeof(g_ui));
    g_store.battery_mv  = 3950u;  /* healthy: above the 3600 mV threshold */
    g_store.usb_present = 0;
}

/* Pack a control cell carrying only `default_id` (once empty, guard clean). */
static void storage_defaults(const char *default_id)
{
    struct ombc_v1_block blk;
    uint8_t raw[OMBC_V1_SIZE];

    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, default_id) == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));
}

static void start_session_manifest(const struct omb_manifest *m,
                                   enum omb_ctrl_flavor flavor,
                                   int32_t countdown_sec, int silent_fast)
{
    struct omb_picker_config cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest             = m;
    cfg.flavor               = flavor;
    cfg.sdam                 = (flavor == OMB_CTRL_FLAVOR_SDAM_V2) ? &g_sdam_map : 0;
    cfg.countdown_sec        = countdown_sec; /* >= 0 overrides manifest timeout */
    cfg.low_batt_threshold_mv = 0u;           /* 0 -> OMB_GUARD_LOW_BATT_MV */
    cfg.silent_fast_boot     = silent_fast;
    g_backend_ops.ctx        = &g_store;
    assert(omb_picker_init(&g_sess, &cfg, &g_backend_ops, &g_ui_ops) == OMB_PICK_OK);
}

static void start_session(enum omb_ctrl_flavor flavor, int32_t countdown_sec,
                          int silent_fast)
{
    start_session_manifest(&g_manifest, flavor, countdown_sec, silent_fast);
}

static const char *launched_id(const struct mock_backend *m, unsigned i)
{
    if ((i >= m->launch_calls) || (i >= 8u)) {
        return 0;
    }
    return m->launched[i]->id;
}

/* =================== Phase 3 acceptance scenarios =================== */

static void test_manifest_sanity(void)
{
    assert(omb_manifest_validate(&g_manifest) == OMB_MERR_OK);
    assert(omb_path_is_safe(g_entries[0].path));
    assert(omb_path_is_safe(g_entries[4].path));
    /* AUTO covers only persistent XNU/Linux: ubuntu/rescue enroll. */
    assert(omb_entry_is_guarded(&g_entries[1]) == true);  /* ubuntu  */
    assert(omb_entry_is_guarded(&g_entries[2]) == true);  /* rescue  */
    /* Windows, ACTION and MAINTENANCE never enroll. */
    assert(omb_entry_is_guarded(&g_entries[4]) == false); /* win     */
    assert(omb_entry_is_guarded(&g_entries[3]) == false); /* android */
    assert(omb_entry_is_guarded(&g_entries[5]) == false); /* maint   */
    /* macos is configured OMB_GUARD_NEVER -> unguarded (strict one-shot). */
    assert(omb_entry_is_guarded(&g_entries[0]) == false);

    /* Alternate manifest (boot.default not the first main-menu entry). */
    assert(omb_manifest_validate(&g_manifest_alt) == OMB_MERR_OK);
    assert(omb_entry_is_guarded(&g_entries_alt[1]) == true); /* ubuntu */
    assert(omb_entry_is_guarded(&g_entries_alt[0]) == false); /* android */
}

static void test_default_countdown_timeout(void)
{
    enum omb_picker_result r;
    unsigned i;

    session_setup();
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 30, 0); /* override: 30 s countdown */

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(g_sess.view.countdown_active == 1);
    assert(g_sess.view.countdown_left_s == 30);
    assert(omb_picker_poll(&g_sess, 29999u) == OMB_PR_RUNNING);
    assert(g_sess.view.countdown_left_s == 1);

    r = omb_picker_poll(&g_sess, 30000u);
    assert(r == OMB_PR_LAUNCH_STARTED);

    /* Single dispatch: later polls keep returning the terminal result. */
    for (i = 0u; i < 5u; i++) {
        assert(omb_picker_poll(&g_sess, 30000u + i * 50000u) == OMB_PR_LAUNCH_STARTED);
    }
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);

    /* Unguarded auto-boot must not touch the control storage at all. */
    assert(g_store.control_read_calls == 1u);
    assert(g_store.control_write_calls == 0u);
    assert(mb_find_event(&g_store, EV_CTRL_WRITE) == -1);
    assert(g_store.power_off_called == 0);
    assert(g_store.reboot_called == 0);

    /* At least two frames with a decreasing countdown display. */
    assert(g_ui.draw_count >= 2u);
    for (i = 1u; (i < g_ui.draw_count) && (i < 16u); i++) {
        assert(g_ui.draw_countdown[i] <= g_ui.draw_countdown[i - 1u]);
    }
    assert(g_ui.draw_countdown[g_ui.draw_count - 1u] < g_ui.draw_countdown[0u]);
}

static void test_user_selection_override(void)
{
    session_setup();
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 30, 0);

    /* First key stops the countdown forever ("first key stops"). */
    omb_picker_feed(&g_sess, OMB_EVT_NEXT, 1000u);
    assert(g_sess.view.countdown_active == 0);
    assert(g_sess.view.focus == 1u);
    /* Cancelled countdown must not auto-launch past the old deadline. */
    assert(omb_picker_poll(&g_sess, 30000u) == OMB_PR_RUNNING);
    assert(g_store.launch_calls == 0u);

    omb_picker_feed(&g_sess, OMB_EVT_NEXT, 1000u);
    assert(g_sess.view.focus == 2u); /* advances (list wraps) */
    assert(omb_picker_poll(&g_sess, 30000u) == OMB_PR_RUNNING);

    omb_picker_feed(&g_sess, OMB_EVT_CONFIRM, 1000u);
    assert(omb_picker_poll(&g_sess, 30000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    /* The FOCUSED entry (rescue), not the manifest default, is launched once. */
    assert(strcmp(launched_id(&g_store, 0u), "rescue") == 0);
}

static void test_one_shot_consumption(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];
    uint32_t gen0;
    unsigned writes_before_session2;

    session_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));
    gen0 = blk.generation;

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    /* ONE_SHOT is consumed by init itself: cleared cell written back FIRST. */
    assert(g_store.control_write_calls == 1u);
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.once_id[0] == '\0');
    assert(dec.generation > gen0);
    assert(strcmp(dec.default_id, "macos") == 0);
    assert(omb_picker_effective_next(&g_sess) == &g_entries[1]);

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "ubuntu") == 0);

    /* Second session against the SAME (now cleared) storage: timeout boots
     * the manifest-persisted default (macos) without touching control storage. */
    memset(&g_ui, 0, sizeof(g_ui));
    writes_before_session2 = g_store.control_write_calls;
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_store.control_write_calls == writes_before_session2); /* no consume */
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 2u); /* mock counters accumulate across sessions */
    assert(strcmp(launched_id(&g_store, 1u), "macos") == 0);
    assert(g_store.control_write_calls == writes_before_session2);
}

static void test_strict_refusal_of_unguarded_default(void)
{
    struct ombc_v1_block dec;
    static const char *const refused[] = { "win", "android", "rescue", "maint" };
    size_t i;

    session_setup();
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    /* STRICT policy: unguarded/action/rollback/maintenance refused as default. */
    for (i = 0u; i < 4u; i++) {
        unsigned before = g_store.control_write_calls;
        assert(omb_picker_set_default(&g_sess, refused[i]) == OMB_PICK_ERR_POLICY);
        assert(g_store.control_write_calls == before); /* no write attempt */
    }

    assert(omb_picker_set_default(&g_sess, "ubuntu") == OMB_PICK_OK);
    assert(g_store.control_write_calls == 1u);
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(strcmp(dec.default_id, "ubuntu") == 0);

    /* One-shot to Windows is legal even though Windows can never be default. */
    assert(omb_picker_set_next(&g_sess, "win") == OMB_PICK_OK);
    assert(g_store.control_write_calls == 2u);
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "win") == 0);

    assert(omb_picker_set_next(&g_sess, "nonexistent") == OMB_PICK_ERR_POLICY);
    assert(g_store.control_write_calls == 2u); /* refusal: no write */
}

static void test_antibootloop_escalation_chain(void)
{
    struct ombc_v1_block dec;
    int w, l;

    session_setup();
    storage_defaults("ubuntu");     /* default ubuntu, once empty, guard clean */
    g_store.usb_present = 1;
    g_store.battery_mv  = 4000u;    /* above the 3600 mV threshold */

    /* ---- Session 1: first fail arms the guard (0x51) BEFORE launching. ---- */
    g_store.launch_fail_next = 1;
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_FAILED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "ubuntu") == 0);
    w = mb_find_event(&g_store, EV_CTRL_WRITE);
    l = mb_find_event(&g_store, EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l)); /* guard commit strictly before launch */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 1u);       /* 0x51 semantics */
    assert(dec.flags == 0u);

    /* ---- Session 2: escalation to rollback rescue commits 0x56 first. ---- */
    mb_reset_log(&g_store);
    g_store.launch_fail_next = 1;
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_FAILED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "rescue") == 0); /* rollback wins */
    w = mb_find_event(&g_store, EV_CTRL_WRITE);
    l = mb_find_event(&g_store, EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l));
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 2u);
    assert((dec.flags & OMBC_V1_FLAG_USING_ROLLBACK) != 0u);  /* 0x56 semantics */

    /* ---- Session 3: third loop trip halts to fastboot, NEVER launches. ---- */
    mb_reset_log(&g_store);
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    /* First poll returns the terminal halt immediately, without any launch. */
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_REBOOT_TO_FASTBOOT);
    assert(g_store.fastboot_called == 1);
    assert(g_store.launch_calls == 0u);
    assert(mb_find_event(&g_store, EV_LAUNCH) == -1);
    w = mb_find_event(&g_store, EV_CTRL_WRITE);
    l = mb_find_event(&g_store, EV_FASTBOOT);
    assert((w >= 0) && (l >= 0) && (w < l)); /* 0x58 committed before the halt */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 0u);                        /* 0x58: count 0 */
    assert((dec.flags & OMBC_V1_FLAG_LAST_FAILED) != 0u);
    /* Terminal: every later poll returns the same result. */
    assert(omb_picker_poll(&g_sess, 123456u) == OMB_PR_REBOOT_TO_FASTBOOT);
}

static void test_low_battery_shutdown_override(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];
    int w, p;

    session_setup();
    /* Enter the exact 2-fail + USING_ROLLBACK state left by session 2 above. */
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "ubuntu") == OMBC_OK);
    blk.guard_fail_count = 2u;
    blk.flags            = OMBC_V1_FLAG_USING_ROLLBACK; /* 0x56 semantics */
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));

    g_store.usb_present = 1;
    g_store.battery_mv  = 3450u; /* below the 3600 mV threshold */

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    /* Low battery overrides USB: clean shutdown instead of fastboot. */
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_SHUTDOWN_REQUESTED);
    assert(g_store.power_off_called == 1);
    assert(g_store.fastboot_called == 0);
    assert(g_store.launch_calls == 0u);
    assert(mb_find_event(&g_store, EV_LAUNCH) == -1);
    w = mb_find_event(&g_store, EV_CTRL_WRITE);
    p = mb_find_event(&g_store, EV_POWER_OFF);
    assert((w >= 0) && (p >= 0) && (w < p)); /* 0x58 committed before power-off */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 0u);                       /* 0x58 semantics */
    assert((dec.flags & OMBC_V1_FLAG_LAST_FAILED) != 0u);
}

static void test_missing_and_corrupt_ombc_refusal(void)
{
    /* (a) Corrupt cell: unpack fails -> banner + strict refusal (never written) */
    session_setup();
    g_store.read_mode = 1; /* every read returns a 0x41-filled foreign cell */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "corrupt") != 0);
    assert(g_sess.control_refused == 1);
    assert(g_store.control_write_calls == 0u);
    assert(omb_picker_set_next(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0); /* manifest default */
    assert(g_store.control_write_calls == 0u);               /* zero, whole session */

    /* (b) Missing cell: control_read I/O error -> same refusal semantics */
    session_setup();
    g_store.read_mode = 2;
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "control unavailable") != 0);
    assert(g_sess.control_refused == 1);
    assert(omb_picker_set_next(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(g_store.control_write_calls == 0u);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(g_store.control_write_calls == 0u);
}

static void test_sdam_flavor_one_shot_and_default(void)
{
    unsigned once_f = 99u, def_f = 99u;
    int w, l;

    /* ---- One-shot consumption through the SDAM flag byte (0xE3) ---- */
    session_setup();
    g_store.flag_byte  = 0xE3u; /* once=UBUNTU, default=MACOS */
    g_store.guard_byte = 0x00u;
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5, 0);

    /* Pending ONCE consumed during init: flag 0x00 written BEFORE any launch. */
    assert(g_store.guard_write_calls == 1u);
    assert(g_store.flag_byte ==
           (uint8_t)omb_bootflag_encode(OMB_ONCE_NONE, OMB_DEF_MACOS)); /* 0x00 */
    assert(omb_bootflag_decode(g_store.flag_byte, &once_f, &def_f) == 0);
    assert(once_f == OMB_ONCE_NONE);
    assert(def_f == OMB_DEF_MACOS);

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "ubuntu") == 0);
    w = mb_find_event(&g_store, EV_GUARD_WRITE);
    l = mb_find_event(&g_store, EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l)); /* consume write before launch */

    /* ---- Fresh session: DEFAULT/ONCE writes through the v2 family ---- */
    memset(&g_ui, 0, sizeof(g_ui));
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5, 0);
    assert(omb_picker_set_default(&g_sess, "ubuntu") == OMB_PICK_OK);
    assert(g_store.flag_byte == 0xE8u); /* encode(NONE, UBUNTU) */
    assert(omb_bootflag_decode(g_store.flag_byte, &once_f, &def_f) == 0);
    assert(once_f == OMB_ONCE_NONE);
    assert(def_f == OMB_DEF_UBUNTU);
    assert(omb_picker_set_next(&g_sess, "android") == OMB_PICK_OK);
    assert(g_store.flag_byte == 0xE9u); /* encode(ANDROID, UBUNTU) */
    assert(omb_bootflag_decode(g_store.flag_byte, &once_f, &def_f) == 0);
    assert(once_f == OMB_ONCE_ANDROID);
    assert(def_f == OMB_DEF_UBUNTU);

    /* ---- Foreign flag byte (0x13): refused read-only, never written ---- */
    session_setup();
    g_store.flag_byte  = 0x13u;
    g_store.guard_byte = 0x00u;
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5, 0);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "foreign") != 0);
    assert(g_sess.control_refused == 1);
    assert(omb_picker_set_next(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(g_store.guard_write_calls == 0u);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0); /* default boots */
    assert(g_store.guard_write_calls == 0u);                 /* zero, whole session */
    assert(g_store.flag_byte == 0x13u);                      /* cell untouched */
}

static void test_guard_commit_before_launch_on_confirm(void)
{
    struct ombc_v1_block dec;
    int w, l;

    session_setup();
    storage_defaults("ubuntu"); /* guarded persistent default */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    assert(omb_picker_effective_next(&g_sess) == &g_entries[1]);
    assert(g_sess.view.focus == 1u); /* initial focus resolves to the default */

    /* CONFIRM dispatches immediately: guard commit THEN backend->launch. */
    omb_picker_feed(&g_sess, OMB_EVT_CONFIRM, 0u);
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "ubuntu") == 0);
    w = mb_find_event(&g_store, EV_CTRL_WRITE);
    l = mb_find_event(&g_store, EV_LAUNCH);
    assert((w >= 0) && (l >= 0) && (w < l)); /* guard commit strictly before launch */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 1u); /* committed count=1 (0x51) */
    assert(dec.flags == 0u);
}

/* ============ Regression pins for the expert-review lib fixes ============ */

/* Fix pin: picker_write_once centrally refuses a foreign/corrupt cell, so an
 * android ACTION dispatch on a refused cell never writes and never reboots. */
static void test_corrupt_cell_android_confirm_never_writes(void)
{
    session_setup();
    g_store.read_mode = 1; /* corrupt control cell: unpack must fail */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_sess.control_refused == 1);

    /* Focus the android action entry (main list: macos,ubuntu,rescue,android,win). */
    omb_picker_feed(&g_sess, OMB_EVT_NEXT, 1000u);
    omb_picker_feed(&g_sess, OMB_EVT_NEXT, 1000u);
    omb_picker_feed(&g_sess, OMB_EVT_NEXT, 1000u);
    assert(g_sess.view.focus == 3u);
    assert(strcmp(g_sess.view.entries[g_sess.view.focus]->id, "android") == 0);

    omb_picker_feed(&g_sess, OMB_EVT_CONFIRM, 1000u);

    /* Refused cell: no write, no reboot, session NOT terminal, banner shown. */
    assert(g_store.control_write_calls == 0u);
    assert(g_store.reboot_called == 0);
    assert(g_sess.dispatch_terminal == 0);
    assert(omb_picker_poll(&g_sess, 1000u) == OMB_PR_RUNNING);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "write failed") != 0);
}

/* Fix pin: picker_default_entry falls back to manifest boot.default when the
 * control mirror carries no usable default (first boot / refused cell). */
static void test_manifest_default_used_when_mirror_empty(void)
{
    session_setup(); /* all-zero (clean baseline) control storage */
    start_session_manifest(&g_manifest_alt, OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    /* Mirror default is empty; main_entries[0] is android (an ACTION entry),
     * but the manifest boot.default "macos" must win as the auto target. */
    assert(omb_picker_effective_next(&g_sess) == &g_entries_alt[3]);
    assert(g_sess.view.focus == 3u); /* focus resolves to the manifest default */

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(g_store.reboot_called == 0);   /* android first tile never dispatched */
    assert(g_store.control_write_calls == 0u);
}

/* Fix pin: picker_dispatch_auto delegates ACTION entries to picker_dispatch
 * (once-write + reboot, never handed to backend->launch at expiry). */
static void test_action_one_shot_auto_dispatch(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];
    uint32_t gen0;

    session_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "android") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));
    gen0 = blk.generation;

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    /* Init consumed the one-shot: cleared cell written back before any boot. */
    assert(g_store.control_write_calls == 1u);
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.once_id[0] == '\0');
    assert(dec.generation > gen0);
    assert(omb_picker_effective_next(&g_sess) == &g_entries[3]); /* android */

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_REBOOT_REQUESTED);
    assert(g_store.reboot_called == 1);
    assert(g_store.launch_calls == 0u);   /* ACTION entry never passed to launch */
    assert(mb_find_event(&g_store, EV_LAUNCH) == -1);
    assert(g_store.control_write_calls == 2u); /* consume, then ONCE=android armed */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "android") == 0); /* one-shot armed for next boot */
    assert(omb_picker_poll(&g_sess, 99999u) == OMB_PR_REBOOT_REQUESTED);
}

/* Fix pin: poll checks dispatch_terminal BEFORE the armed terminal block,
 * and picker_launch clears armed terminal/guard state: a manual CONFIRM
 * supersedes an init-armed 0x58 guard halt and must not power-cycle. */
static void test_manual_confirm_supersedes_armed_halt(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];
    unsigned i;

    session_setup(); /* usb absent, battery healthy -> halt SHUTDOWN semantics */
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "ubuntu") == OMBC_OK);
    blk.guard_fail_count = 2u; /* count >= 2: guard halt is armed at init */
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_sess.view.focus == 1u); /* auto target ubuntu */

    /* BEFORE any poll: move focus to the unguarded macos and CONFIRM it. */
    omb_picker_feed(&g_sess, OMB_EVT_PREV, 1000u);
    assert(g_sess.view.focus == 0u);
    assert(strcmp(g_sess.view.entries[0]->id, "macos") == 0);
    omb_picker_feed(&g_sess, OMB_EVT_CONFIRM, 1000u);

    /* Launch took over this boot: terminal forever, no power actions, and the
     * armed 0x58 halt commit is gone (macos unguarded -> zero writes total). */
    for (i = 0u; i < 4u; i++) {
        assert(omb_picker_poll(&g_sess, 1000u + i * 10000u) == OMB_PR_LAUNCH_STARTED);
    }
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(g_store.power_off_called == 0);
    assert(g_store.fastboot_called == 0);
    assert(g_store.control_write_calls == 0u); /* no 0x58 commit, no guard commit */
    assert(mb_find_event(&g_store, EV_CTRL_WRITE) == -1);
    assert(mb_find_event(&g_store, EV_POWER_OFF) == -1);

    /* Storage guard state is untouched (still count=2, no LAST_FAILED). */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 2u);
    assert(dec.flags == 0u);
}

/* Fix pin: OMB_EVT_TICK is a frame tick, not a mapped input event: it must
 * NOT cancel the countdown. */
static void test_tick_does_not_cancel_countdown(void)
{
    session_setup();
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    omb_picker_feed(&g_sess, OMB_EVT_TICK, 1000u);
    assert(g_sess.countdown_cancelled == 0);
    assert(g_sess.view.countdown_active == 1);

    assert(omb_picker_poll(&g_sess, 1000u) == OMB_PR_RUNNING);
    assert(g_sess.view.countdown_active == 1);
    assert(g_sess.view.countdown_left_s == 5);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_RUNNING);

    /* Auto-launch still happens, exactly once. */
    assert(omb_picker_poll(&g_sess, 6000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(omb_picker_poll(&g_sess, 7000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
}

/* Fix pin: SDAM writes are refused with ERR_POLICY while the guard byte in
 * the (flag, guard) cell is foreign — the whole write must never happen. */
static void test_sdam_foreign_guard_refuses_flag_writes(void)
{
    session_setup();
    g_store.flag_byte  = 0x00u; /* owned baseline flag: once=NONE, def=MACOS */
    g_store.guard_byte = 0x77u; /* foreign guard byte (0x77 has no 0x5x nibble) */
    start_session(OMB_CTRL_FLAVOR_SDAM_V2, 5, 0);

    assert(g_store.guard_read_calls == 1u);
    assert(g_sess.control_refused == 0); /* flag itself is owned: not refused */

    /* All writer requests refused: zero guard writes attempted. */
    assert(omb_picker_set_next(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(g_store.guard_write_calls == 0u);
    assert(omb_picker_set_default(&g_sess, "ubuntu") == OMB_PICK_ERR_POLICY);
    assert(g_store.guard_write_calls == 0u);
    assert(omb_picker_clear_next(&g_sess) == OMB_PICK_ERR_POLICY);
    assert(g_store.guard_write_calls == 0u);

    /* Countdown expiry still boots the mapped default, writing nothing. */
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(g_store.guard_write_calls == 0u); /* zero, whole session */
    assert(g_store.flag_byte == 0x00u);      /* cell untouched */
    assert(g_store.guard_byte == 0x77u);     /* foreign byte untouched */
}

/* Fix pin: never launch without a committed guard; a failed commit shows a
 * banner, cancels the countdown (no hot-loop retry) and stays RUNNING. */
static void test_guard_commit_failure_never_launches(void)
{
    struct ombc_v1_block dec;

    session_setup();
    storage_defaults("ubuntu"); /* guarded persistent default */
    g_store.control_write_fail_next = 1; /* the init-armed 0x51 commit will fail */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_store.control_write_calls == 0u); /* init itself writes nothing */

    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_RUNNING); /* no launch! */
    assert(g_store.launch_calls == 0u);
    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "guard commit failed") != 0);
    assert(g_sess.view.countdown_active == 0);
    assert(g_sess.countdown_cancelled == 1);
    assert(g_store.control_write_calls == 1u); /* the single failed commit */

    /* No infinite retry loop: later polls do not touch control storage. */
    assert(omb_picker_poll(&g_sess, 6000u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 7000u) == OMB_PR_RUNNING);
    assert(g_store.control_write_calls == 1u);

    /* Knob auto-disarmed (fails exactly once): CONFIRM ubuntu now commits and
     * launches exactly once (mirror count=1 escalates to the rollback). */
    assert(g_store.control_write_fail_next == 0);
    omb_picker_feed(&g_sess, OMB_EVT_CONFIRM, 7500u);
    assert(omb_picker_poll(&g_sess, 8000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(g_store.control_write_calls == 2u); /* failed attempt + committed 0x56 */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(dec.guard_fail_count == 2u);
    assert((dec.flags & OMBC_V1_FLAG_USING_ROLLBACK) != 0u);
}

/* Fix pin: a failed one-shot consume write falls back to the manifest
 * default; the storage keeps the stale id (no successful write happened). */
static void test_one_shot_consume_write_failure_falls_back(void)
{
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];

    session_setup();
    ombc_v1_init(&blk);
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    memcpy(g_store.raw, raw, sizeof(raw));
    g_store.control_write_fail_next = 1; /* consume write during init fails */

    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);

    assert(g_ui.banner_count >= 1u);
    assert(strstr(ui_last_banner(&g_ui), "one-shot consume write failed") != 0);
    assert(g_sess.control_refused == 1);
    /* One-shot dropped: the effective next boot is the default, not ubuntu. */
    assert(omb_picker_effective_next(&g_sess) == &g_entries[0]);

    /* Storage untouched: the consume write never succeeded. */
    assert(g_store.control_write_calls == 1u); /* the failed attempt only */
    assert(ombc_v1_unpack(g_store.raw, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "ubuntu") == 0);

    /* Countdown expiry boots the manifest DEFAULT (not ubuntu). */
    assert(omb_picker_poll(&g_sess, 0u) == OMB_PR_RUNNING);
    assert(omb_picker_poll(&g_sess, 5000u) == OMB_PR_LAUNCH_STARTED);
    assert(g_store.launch_calls == 1u);
    assert(strcmp(launched_id(&g_store, 0u), "macos") == 0);
    assert(g_store.control_write_calls == 1u); /* still no successful write */
}

/* Fix pin: omb_picker_deinit releases the fixed 8-slot side table (a leak
 * would make the 9th init fail), is safe twice / on NULL, and allows a
 * fresh re-init over the same storage afterwards. */
static struct omb_picker_session g_slot_sessions[9];

static void test_deinit_releases_slots_and_is_safe(void)
{
    struct omb_picker_config cfg;
    size_t i;

    session_setup();
    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest      = &g_manifest;
    cfg.flavor        = OMB_CTRL_FLAVOR_OMBC_V1;
    cfg.countdown_sec = 5;
    g_backend_ops.ctx = &g_store;

    /* 9 distinct session addresses with only 8 slots: each init succeeds
     * only because the previous deinit released its slot. */
    for (i = 0u; i < 9u; i++) {
        assert(omb_picker_init(&g_slot_sessions[i], &cfg, &g_backend_ops,
                               &g_ui_ops) == OMB_PICK_OK);
        assert(g_slot_sessions[i].view.count > 0u);
        omb_picker_deinit(&g_slot_sessions[i]);
    }

    /* Double-deinit is a safe no-op; NULL is a safe no-op. ASan-clean. */
    omb_picker_deinit(&g_slot_sessions[0]);
    omb_picker_deinit(&g_slot_sessions[0]);
    omb_picker_deinit(0);
    assert(g_slot_sessions[0].view.count == 0u); /* struct was zeroed */

    /* Same static storage hosts a fresh init over the same mock storage. */
    assert(omb_picker_init(&g_slot_sessions[0], &cfg, &g_backend_ops,
                           &g_ui_ops) == OMB_PICK_OK);
    assert(g_slot_sessions[0].view.count > 0u);
    omb_picker_deinit(&g_slot_sessions[0]);
}

/* Fix pin: a failed init unbinds the slot and neutralizes the public view
 * so stray API calls cannot dereference stale pointers. */
static void test_failed_init_neutralizes_view(void)
{
    struct omb_picker_config cfg;

    session_setup();

    /* Start healthy first so the neutralization is observable (count > 0). */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_sess.view.count > 0u);
    assert(omb_picker_effective_next(&g_sess) != 0);

    /* Case A: NULL manifest -> OMB_PICK_ERR_NO_MANIFEST. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest = 0;
    cfg.flavor   = OMB_CTRL_FLAVOR_OMBC_V1;
    assert(omb_picker_init(&g_sess, &cfg, &g_backend_ops, &g_ui_ops)
           == OMB_PICK_ERR_NO_MANIFEST);
    assert(g_sess.view.count == 0u);
    assert(g_sess.view.entries == 0);
    assert(omb_picker_effective_next(&g_sess) == 0);

    /* Case B: SDAM flavor without the required mapping table -> ERR_ARG. */
    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest = &g_manifest;
    cfg.flavor   = OMB_CTRL_FLAVOR_SDAM_V2;
    cfg.sdam     = 0;
    assert(omb_picker_init(&g_sess, &cfg, &g_backend_ops, &g_ui_ops)
           == OMB_PICK_ERR_ARG);
    assert(g_sess.view.count == 0u);
    assert(g_sess.view.entries == 0);
    assert(omb_picker_effective_next(&g_sess) == 0);

    /* Session is usable again after a successful re-init (slot was freed). */
    start_session(OMB_CTRL_FLAVOR_OMBC_V1, 5, 0);
    assert(g_sess.view.count > 0u);
}

int main(void)
{
    test_manifest_sanity();
    test_default_countdown_timeout();
    test_user_selection_override();
    test_one_shot_consumption();
    test_strict_refusal_of_unguarded_default();
    test_antibootloop_escalation_chain();
    test_low_battery_shutdown_override();
    test_missing_and_corrupt_ombc_refusal();
    test_sdam_flavor_one_shot_and_default();
    test_guard_commit_before_launch_on_confirm();
    test_corrupt_cell_android_confirm_never_writes();
    test_manifest_default_used_when_mirror_empty();
    test_action_one_shot_auto_dispatch();
    test_manual_confirm_supersedes_armed_halt();
    test_tick_does_not_cancel_countdown();
    test_sdam_foreign_guard_refuses_flag_writes();
    test_guard_commit_failure_never_launches();
    test_one_shot_consume_write_failure_falls_back();
    test_deinit_releases_slots_and_is_safe();
    test_failed_init_neutralizes_view();

    printf("C11 picker state-machine conformance tests: ALL PASS (20 functions)\n");
    return 0;
}
