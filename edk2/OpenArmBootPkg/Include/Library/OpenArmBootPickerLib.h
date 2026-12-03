/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBootPickerLib — Portable, Hardware-Agnostic UEFI Boot Picker State Machine.
 *
 * Implements OpenArmBoot Spec 01/02/03 picker semantics as a pure freestanding
 * C11 poll-based state machine with ZERO heap allocation, ZERO libc calls and
 * ZERO floating-point/SIMD usage. All hardware and platform dependencies are
 * injected through two thin vtables:
 *
 *   OAB_BACKEND_OPS  — control/guard storage, power actions and OS launch.
 *   OAB_UI_OPS       — frame rendering and banner output (text, GOP, touch...).
 *
 * The library is UI- and hardware-agnostic: an ARM64 tablet DXE driver, an
 * Apple Silicon loader, a Raspberry Pi firmware or a generic x86_64 UEFI
 * application all integrate by supplying these two vtables plus a parsed
 * `armboot.toml` manifest (see OpenArmBootPkg README).
 *
 * Threading model: single-threaded, non-blocking. The owner polls
 * oab_picker_poll(now_ms) from its main loop and feeds oab_picker_feed()
 * with logical input events. `now_ms` is a monotonic millisecond counter
 * supplied by the caller, so host unit tests are fully deterministic.
 */
#ifndef OPENARMBOOT_PICKER_LIB_H
#define OPENARMBOOT_PICKER_LIB_H

#include <stddef.h>
#include <stdint.h>

#include "../../../../include/openarmboot/bootflag.h"
#include "../../../../include/openarmboot/bootguard.h"
#include "../../../../include/openarmboot/manifest.h"
#include "../../../../include/openarmboot/oabc_v1.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OAB_UI_OPS      struct oab_ui_ops
#define OAB_BACKEND_OPS struct oab_backend_ops

#define OAB_PICKER_MAX_ENTRIES OAB_MANIFEST_MAX_ENTRIES

/* ---- Status codes ---- */
enum oab_picker_status {
    OAB_PICK_OK            = 0,  /* success */
    OAB_PICK_ERR_ARG       = -1, /* NULL/out-of-contract argument */
    OAB_PICK_ERR_NO_MANIFEST = -2, /* cfg->manifest missing/invalid version */
    OAB_PICK_ERR_NO_ENTRIES  = -3, /* no enabled entry in manifest */
    OAB_PICK_ERR_POLICY    = -4, /* refused by policy: unknown id, unguarded or
                                  * non-persistent target as persistent default,
                                  * foreign/corrupt control cell (never written) */
    OAB_PICK_ERR_CONTROL_IO = -5 /* backend control/guard read or verified write failed */
};

/* ---- Logical input events (Spec 03 §5.1 reduction) ---- */
enum oab_picker_event {
    OAB_EVT_NONE    = 0,
    OAB_EVT_TICK,      /* periodic frame tick (also drives redraw) */
    OAB_EVT_PREV,      /* Volume-Up / Left / Up / swipe-right */
    OAB_EVT_NEXT,      /* Volume-Down / Right / Down / swipe-left */
    OAB_EVT_CONFIRM,   /* Power short-press / Enter / Space / tap */
    OAB_EVT_BACK,      /* Esc / Backspace: toggle full diagnostic menu */
    OAB_EVT_PAUSE      /* stop the countdown without changing focus */
};

/* ---- Terminal results reported through oab_picker_poll() ---- */
enum oab_picker_result {
    OAB_PR_RUNNING         = 0, /* session alive; keep polling */
    OAB_PR_LAUNCH_STARTED,      /* backend->launch dispatched (terminal) */
    OAB_PR_LAUNCH_FAILED,       /* launch returned failure; fallback armed */
    OAB_PR_REBOOT_REQUESTED,    /* android-style action: once written + reboot */
    OAB_PR_SHUTDOWN_REQUESTED,  /* power_off dispatched (guard/low-battery) */
    OAB_PR_REBOOT_TO_FASTBOOT,  /* fastboot/recovery dispatched */
    OAB_PR_IDLE_WAIT_INPUT      /* no countdown: wait indefinitely for input */
};

/* ---- Control storage flavor ---- */
enum oab_ctrl_flavor {
    OAB_CTRL_FLAVOR_OABC_V1 = 0, /* 64-byte OABCv1 block (UEFI NVRAM / pstore / ESP file) */
    OAB_CTRL_FLAVOR_SDAM_V2      /* PMIC SDAM v2: 1-byte boot flag + 1-byte guard */
};

/*
 * SDAM v2 field -> manifest entry-id mapping (required iff flavor is SDAM_V2).
 * `once_ids` is indexed by enum oab_once_field (0..3), `default_ids` by
 * enum oab_default_field (0..3). Entries set to NULL (or not present in the
 * manifest) are not bootable through that field; reverse lookups fail with
 * OAB_PICK_ERR_POLICY.
 */
struct oab_sdam_mapping {
    const char *once_ids[4];
    const char *default_ids[4];
};

/*
 * Platform launch/control/power backend.
 * All write paths MUST be atomic with read-back verification; return
 * 0 on success, negative on failure. Optional hooks may be NULL:
 * battery_mv/usb_present (reported as unknown), payload_available
 * (manifest trust), enter_fastboot (falls back to reboot).
 */
struct oab_backend_ops {
    void *ctx;

    /* OABCv1 flavor: read/write the 64-byte control block. */
    int (*control_read)(void *ctx, uint8_t raw[OABC_V1_SIZE]);
    int (*control_write_verified)(void *ctx, const uint8_t raw[OABC_V1_SIZE]);

    /* SDAM v2 flavor: read/write flag byte (0x49) + guard byte (0x4A). */
    int (*guard_read)(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte);
    int (*guard_write_verified)(void *ctx, uint8_t flag_byte, uint8_t guard_byte);

    /* Power & battery inputs for the anti-bootloop guard. */
    unsigned (*battery_mv)(void *ctx); /* 0 = unknown */
    int (*usb_present)(void *ctx);     /* 0 = unknown/absent */
    void (*power_off)(void *ctx);
    void (*reboot)(void *ctx);
    void (*enter_fastboot)(void *ctx);

    /*
     * Launch an entry (LoadImage/StartImage or pre-OS jump). Normally never
     * returns; returning a negative value reports a boot failure and the
     * picker arms its fallback (rollback -> default -> recovery).
     */
    int (*launch)(void *ctx, const struct oab_entry *entry);

    /* Optional payload existence probe; NULL = trust the manifest. */
    int (*payload_available)(void *ctx, const struct oab_entry *entry);
};

/* ---- View snapshot handed to the UI renderer ---- */
struct oab_picker_view {
    const struct oab_entry *const *entries; /* visible entries (main or full menu) */
    size_t       count;
    size_t       focus;                     /* index into entries */
    int          full_menu;                 /* 0 = main OS tiles, 1 = BACK diagnostic menu */
    int          countdown_active;
    int          countdown_left_s;          /* clamped display value (Spec 03 §4) */
    const char  *banner;                    /* latest status/error text, NULL = none */
};

/* ---- UI renderer backend ---- */
struct oab_ui_ops {
    void *ctx;
    void (*draw_frame)(void *ctx, const struct oab_picker_view *view);
    void (*banner)(void *ctx, const char *msg); /* error/status text line */
};

/* ---- Picker configuration ---- */
struct oab_picker_config {
    const struct oab_manifest     *manifest;
    enum oab_ctrl_flavor           flavor;
    const struct oab_sdam_mapping *sdam;            /* required iff flavor == SDAM_V2 */
    int32_t                        countdown_sec;   /* >= 0 overrides manifest boot.timeout_sec */
    uint16_t                       low_batt_threshold_mv; /* 0 -> OAB_GUARD_LOW_BATT_MV */
    int                            silent_fast_boot; /* honor timeout==0 immediate boot (Spec 03 §4) */
};

/* ---- Picker session (allocate statically; MUST NOT be moved after init) ----
 *
 * The library keeps per-session bookkeeping (pending one-shot winner,
 * auto-boot target, guard/countdown arming, redraw state) in a fixed static
 * side table keyed by the session pointer — never on the heap. At most
 * OAB_PICKER_MAX_SESSIONS (8) sessions may be live at once; a slot is
 * released by oab_picker_deinit(), by re-initializing the same session
 * pointer, or automatically when oab_picker_init() fails (a failed init
 * leaves the session unbound and its public view neutralized).
 */
struct oab_picker_session {
    struct oab_picker_view         view;          /* updated by the library */
    const struct oab_manifest     *manifest;
    const struct oab_backend_ops  *backend;
    const struct oab_ui_ops       *ui;
    struct oab_picker_config       cfg;

    /* Mirrored control state (canonical form always kept in ctrl). */
    struct oabc_v1_block           ctrl;          /* OABCv1 mirror (always maintained) */
    uint8_t                        sdam_flag;     /* SDAM v2 flag byte mirror */
    uint8_t                        sdam_guard;    /* SDAM v2 guard byte mirror */
    int                            control_refused; /* foreign/corrupt cell: writes forbidden */

    const struct oab_entry        *main_entries[OAB_PICKER_MAX_ENTRIES];
    const struct oab_entry        *menu_entries[OAB_PICKER_MAX_ENTRIES];

    int                            countdown_cancelled; /* first key stops countdown forever */
    int                            dispatch_terminal;   /* launch/reboot/shutdown already done */
    uint32_t                       deadline_ms;
    uint32_t                       last_poll_ms;
    uint8_t                        have_deadline;
    enum oab_picker_result         last_result;
};

/* ---- API ---- */

/*
 * Initialize a picker session:
 *   - validates cfg/manifest,
 *   - reads control state through the backend (OABCv1 or SDAM v2),
 *   - strictly refuses (banner + no writes) a foreign/corrupt control cell,
 *   - atomically consumes any pending ONE_SHOT target (writes back the
 *     cleared cell before any launch) and resolves the initial focus
 *     (one-shot -> guard escalation -> manifest default -> first enabled),
 *   - arms the anti-bootloop guard for auto-booted guarded entries
 *     (0x00 -> 0x51 -> 0x56 -> 0x58 escalation per Spec 02),
 *   - draws the initial frame.
 * Returns OAB_PICK_OK and a RUNNING/IDLE/terminal last_result. The session
 * is never launched by init itself; the first launch happens at poll time.
 */
enum oab_picker_status oab_picker_init(
    struct oab_picker_session    *session,
    const struct oab_picker_config *cfg,
    const struct oab_backend_ops *backend,
    const struct oab_ui_ops      *ui);

/* Feed one logical input event. Any non-NONE input event (except TICK)
 * permanently cancels the countdown (first key stops). TICK is the frame
 * tick only: it drives the coalesced redraw and never cancels the countdown.
 * PREV/NEXT move focus (wrapping), BACK toggles the full diagnostic menu,
 * CONFIRM dispatches the focused entry immediately (guard commit before
 * launch for guarded entries; one-shot only for unguarded OS entries). */
void oab_picker_feed(struct oab_picker_session *session, enum oab_picker_event event, uint32_t now_ms);

/*
 * Advance the state machine to `now_ms`:
 *   - redraws on view changes (focus, countdown second, banner, menu),
 *   - dispatches the pending launch exactly once when the countdown expires
 *     (single dispatch; later polls keep returning the terminal result),
 *   - performs guard-arm -> launch -> fallback chaining.
 * Returns the latest result each call.
 */
enum oab_picker_result oab_picker_poll(struct oab_picker_session *session, uint32_t now_ms);

/* Persist ONCE = id (one-shot, atomic consume-before-launch semantics).
 * Unknown id / disabled entry -> OAB_PICK_ERR_POLICY. */
enum oab_picker_status oab_picker_set_next(struct oab_picker_session *session, const char *id);

/* Persist DEFAULT = id. STRICT POLICY: only enabled persistent XNU/Linux/EFI
 * entries qualify. Unguarded OS entries (Windows), action entries and
 * maintenance/rollback roles are refused with OAB_PICK_ERR_POLICY. */
enum oab_picker_status oab_picker_set_default(struct oab_picker_session *session, const char *id);

/* Clear a pending ONE_SHOT (keeps DEFAULT). */
enum oab_picker_status oab_picker_clear_next(struct oab_picker_session *session);

/* Factory reset: ONCE = none, DEFAULT = manifest boot.default. */
enum oab_picker_status oab_picker_reset(struct oab_picker_session *session);

/* Resolved entry that the next boot will attempt (one-shot winner or default). */
const struct oab_entry *oab_picker_effective_next(const struct oab_picker_session *session);

/* Release the session's bookkeeping slot (see the session struct note above)
 * and zero the whole session struct, so the same static storage may host a
 * fresh oab_picker_init(). Safe to call twice and on a never-initialized
 * (zeroed) session: it releases any slot bound for the pointer and leaves a
 * clean zeroed struct. After deinit the picker API must not be used again
 * until a fresh oab_picker_init() succeeds. */
void oab_picker_deinit(struct oab_picker_session *session);

#ifdef __cplusplus
}
#endif

#endif /* OPENARMBOOT_PICKER_LIB_H */
