/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBootPickerLib — portable, hardware-agnostic UEFI boot picker state
 * machine (OpenMultiBoot Spec 01/02/03).
 *
 * Strictly freestanding C11: ZERO libc calls (no strcmp/memcpy/strlen — the
 * tiny local helpers below replace them), ZERO heap allocation, ZERO floating
 * point / SIMD. All hardware access is injected through the OMB_UI_OPS and
 * OMB_BACKEND_OPS vtables declared in OpenMultiBootPickerLib.h.
 *
 * Extra per-session bookkeeping (pending one-shot, auto target, guard byte
 * pending, countdown arming, dirty flag) is kept in a fixed-size static side
 * table keyed by the session pointer. Sessions are statically allocated and
 * MUST NOT be moved after init (header contract), so pointer identity is a
 * stable key. This keeps the public struct layout byte-for-byte as specified.
 */

#include "../../Include/Library/OpenMultiBootPickerLib.h"

/* ---- Freestanding local byte/string helpers (zero libc) ---- */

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

/* Byte-wise copy: keeps struct assignment away from the compiler's implicit
 * libc memcpy (the library must be zero-libc even inside struct copies). */
static void omb_copy_local(void *dst, const void *src, size_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    uint8_t *d = (uint8_t *)dst;
    size_t i;
    for (i = 0u; i < len; i++) {
        d[i] = s[i];
    }
}

static void picker_mirror_id(char dst[OMBC_V1_ID_MAX_BYTES + 1u], const char *id)
{
    size_t len;
    size_t i;
    omb_zero_local(dst, OMBC_V1_ID_MAX_BYTES + 1u);
    if (id == 0) {
        return;
    }
    len = omb_strnlen_local(id, OMBC_V1_ID_MAX_BYTES);
    for (i = 0u; i < len; i++) {
        dst[i] = id[i];
    }
}

/* ---- Banner texts: static literals (view.banner may outlive the call) ---- */

static const char *const k_banner_ctrl_unavail  = "control unavailable";
static const char *const k_banner_ctrl_corrupt  = "corrupt control block refused";
static const char *const k_banner_flag_foreign  = "foreign boot flag refused";
static const char *const k_banner_consume_fail  = "one-shot consume write failed";
static const char *const k_banner_once_missing  = "one-shot target missing, using default";
static const char *const k_banner_ctrl_write    = "control write failed";
static const char *const k_banner_guard_commit  = "guard commit failed";
static const char *const k_banner_launch        = "boot failed";
static const char *const k_banner_action_na     = "action not available";

/* ---- Per-session side state (no heap; fixed static table) ---- */

#define OMB_PICKER_MAX_SESSIONS 8
#define PICKER_NO_GUARD_BYTE    0xFFFFFFFFu

struct picker_state {
    const struct omb_picker_session *session; /* NULL = free slot */
    const struct omb_entry *pending_once;     /* resolved one-shot winner */
    const struct omb_entry *auto_target;      /* countdown auto-boot target */
    int32_t  armed_sec;                       /* >= 0: countdown armed, waiting for first now_ms; -1: none */
    int      terminal_pending;                /* -1: none; else pending terminal omb_picker_result */
    unsigned terminal_guard_byte;             /* guard byte to commit before the terminal halt */
    int      silent_fast;                     /* silent fast-boot: dispatch auto target at first poll */
    unsigned guard_pending;                   /* guard byte to commit before auto-target launch, or NO_GUARD */
    int      dirty;                           /* view changed: coalesced draw_frame */
    int      latched;                         /* first now_ms seen (deadline computed) */
    int      last_seconds;                    /* last countdown value handed to the renderer */
    size_t   main_count;
    size_t   menu_count;
};

static struct picker_state g_picker_states[OMB_PICKER_MAX_SESSIONS];

static struct picker_state *picker_state_bind(struct omb_picker_session *session)
{
    size_t i;
    /* Re-entrant init on the same session pointer resets its slot. */
    for (i = 0u; i < (size_t)OMB_PICKER_MAX_SESSIONS; i++) {
        if (g_picker_states[i].session == session) {
            omb_zero_local(&g_picker_states[i], sizeof(g_picker_states[i]));
            g_picker_states[i].session        = session;
            g_picker_states[i].armed_sec      = -1;
            g_picker_states[i].terminal_pending = -1;
            g_picker_states[i].terminal_guard_byte = PICKER_NO_GUARD_BYTE;
            g_picker_states[i].guard_pending  = PICKER_NO_GUARD_BYTE;
            g_picker_states[i].last_seconds   = -1;
            return &g_picker_states[i];
        }
    }
    for (i = 0u; i < (size_t)OMB_PICKER_MAX_SESSIONS; i++) {
        if (g_picker_states[i].session == 0) {
            omb_zero_local(&g_picker_states[i], sizeof(g_picker_states[i]));
            g_picker_states[i].session        = session;
            g_picker_states[i].armed_sec      = -1;
            g_picker_states[i].terminal_pending = -1;
            g_picker_states[i].terminal_guard_byte = PICKER_NO_GUARD_BYTE;
            g_picker_states[i].guard_pending  = PICKER_NO_GUARD_BYTE;
            g_picker_states[i].last_seconds   = -1;
            return &g_picker_states[i];
        }
    }
    return 0;
}

static struct picker_state *picker_state_get(struct omb_picker_session *session)
{
    size_t i;
    for (i = 0u; i < (size_t)OMB_PICKER_MAX_SESSIONS; i++) {
        if (g_picker_states[i].session == session) {
            return &g_picker_states[i];
        }
    }
    return 0;
}

static const struct picker_state *picker_state_find(
    const struct omb_picker_session *session)
{
    size_t i;
    for (i = 0u; i < (size_t)OMB_PICKER_MAX_SESSIONS; i++) {
        if (g_picker_states[i].session == (const struct omb_picker_session *)session) {
            return &g_picker_states[i];
        }
    }
    return 0;
}

/* Unbind the side-table slot for a session (releases its bookkeeping). */
static void picker_state_unbind(struct omb_picker_session *session)
{
    size_t i;
    if (session == 0) {
        return;
    }
    for (i = 0u; i < (size_t)OMB_PICKER_MAX_SESSIONS; i++) {
        if (g_picker_states[i].session == session) {
            omb_zero_local(&g_picker_states[i], sizeof(g_picker_states[i]));
            return;
        }
    }
}

/*
 * Failed init: unbind any slot bound for this session so a subsequent
 * picker_state_get() returns 0, and neutralize the public view so a stray
 * API call on a half-initialized session cannot dereference stale pointers.
 */
static void picker_init_fail(struct omb_picker_session *session)
{
    if (session == 0) {
        return;
    }
    picker_state_unbind(session);
    session->view.entries          = 0;
    session->view.count            = 0u;
    session->view.focus            = 0u;
    session->view.full_menu        = 0;
    session->view.banner           = 0;
    session->view.countdown_active = 0;
    session->view.countdown_left_s = 0;
}

/* ---- Banner + coalesced redraw ---- */

static void picker_banner(struct omb_picker_session *s, const char *msg)
{
    struct picker_state *st = picker_state_get(s);
    s->view.banner = msg;
    if (st != 0) {
        st->dirty = 1;
    }
    if ((s->ui != 0) && (s->ui->banner != 0)) {
        s->ui->banner(s->ui->ctx, msg);
    }
}

static void picker_flush(struct omb_picker_session *s)
{
    struct picker_state *st = picker_state_get(s);
    if ((st != 0) && st->dirty) {
        st->dirty = 0;
        if ((s->ui != 0) && (s->ui->draw_frame != 0)) {
            s->ui->draw_frame(s->ui->ctx, &s->view);
        }
    }
}

/* ---- Entry lookup helpers (menu list = all enabled entries) ---- */

static const struct omb_entry *picker_find_entry(
    const struct omb_picker_session *s, const char *id)
{
    const struct picker_state *st = picker_state_find(s);
    size_t i;
    if ((st == 0) || (id == 0) || (id[0] == '\0')) {
        return 0;
    }
    for (i = 0u; i < st->menu_count; i++) {
        if (omb_streq_local(s->menu_entries[i]->id, id)) {
            return s->menu_entries[i];
        }
    }
    return 0;
}

/* Resolve entry->rollback_id to an enabled, same-type ROLLBACK-role entry. */
static const struct omb_entry *picker_resolve_rollback(
    const struct omb_picker_session *s, const struct omb_entry *entry)
{
    const struct picker_state *st = picker_state_find(s);
    size_t i;
    if ((st == 0) || (entry == 0) || (entry->rollback_id == 0) ||
        (entry->rollback_id[0] == '\0'))
    {
        return 0;
    }
    for (i = 0u; i < st->menu_count; i++) {
        const struct omb_entry *rb = s->menu_entries[i];
        if (omb_streq_local(rb->id, entry->rollback_id) &&
            (rb->role == OMB_ROLE_ROLLBACK) && (rb->type == entry->type))
        {
            return rb;
        }
    }
    return 0;
}

/* Focus the given entry within the currently visible list (if present). */
static void picker_focus_entry(struct omb_picker_session *s, const struct omb_entry *entry)
{
    struct picker_state *st = picker_state_get(s);
    size_t i;
    if (st == 0) {
        return;
    }
    for (i = 0u; i < s->view.count; i++) {
        if (s->view.entries[i] == entry) {
            s->view.focus = i;
            st->dirty = 1;
            return;
        }
    }
}

/* ---- Guard byte mirror (authoritative within a session; no new reads) ---- */

static unsigned picker_guard_byte(const struct omb_picker_session *s)
{
    unsigned flags = 0u;
    if (s->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        return (unsigned)s->sdam_guard;
    }
    if ((s->ctrl.flags & OMBC_V1_FLAG_USING_ROLLBACK) != 0u) {
        flags |= OMB_GUARD_FLAG_ROLLBACK;
    }
    if ((s->ctrl.flags & OMBC_V1_FLAG_LAST_FAILED) != 0u) {
        flags |= OMB_GUARD_FLAG_LAST_FAIL;
    }
    return omb_guard_encode((unsigned)s->ctrl.guard_fail_count, flags);
}

/* ---- Flavor-aware write paths (all atomic with backend read-back verify) ---- */

static int picker_ctrl_write(struct omb_picker_session *s)
{
    uint8_t raw[OMBC_V1_SIZE];
    int rc;
    if (s->backend->control_write_verified == 0) {
        return -1;
    }
    rc = ombc_v1_pack(&s->ctrl, raw);
    if (rc != OMBC_OK) {
        return -1;
    }
    return s->backend->control_write_verified(s->backend->ctx, raw);
}

/* SDAM: apply a writer request to the flag mirror, then verified write.
 * Returns 0 on success, -1 on I/O/apply failure, and -2 for a policy refusal
 * (foreign guard byte in the cell: Spec 02 "绝不写入" — the (flag, guard)
 * write would rewrite a foreign guard byte, so the whole write is refused). */
static int picker_sdam_apply_write(struct omb_picker_session *s, int req)
{
    unsigned new_flag = 0u;
    if ((s->cfg.sdam == 0) || (s->backend->guard_write_verified == 0)) {
        return -1;
    }
    if (omb_bootflag_apply(s->sdam_flag, req, &new_flag) != 0) {
        return -1;
    }
    if (!omb_guard_ours((unsigned)s->sdam_guard)) {
        return -2;
    }
    if (s->backend->guard_write_verified(
            s->backend->ctx, (uint8_t)new_flag, s->sdam_guard) != 0)
    {
        return -1;
    }
    s->sdam_flag = (uint8_t)new_flag;
    return 0;
}

/* Commit a guard byte (post-launch anti-bootloop count) through the flavor. */
static int picker_guard_commit(struct omb_picker_session *s, unsigned next_byte)
{
    if (!omb_guard_ours(next_byte)) {
        return -1;
    }
    if (s->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        if (s->backend->guard_write_verified == 0) {
            return -1;
        }
        if (s->backend->guard_write_verified(
                s->backend->ctx, s->sdam_flag, (uint8_t)next_byte) != 0)
        {
            return -1;
        }
        s->sdam_guard = (uint8_t)next_byte;
        return 0;
    }
    s->ctrl.guard_fail_count = (uint8_t)omb_guard_count(next_byte);
    s->ctrl.flags = 0u;
    if ((omb_guard_flags(next_byte) & OMB_GUARD_FLAG_ROLLBACK) != 0u) {
        s->ctrl.flags |= OMBC_V1_FLAG_USING_ROLLBACK;
    }
    if ((omb_guard_flags(next_byte) & OMB_GUARD_FLAG_LAST_FAIL) != 0u) {
        s->ctrl.flags |= OMBC_V1_FLAG_LAST_FAILED;
    }
    return picker_ctrl_write(s);
}

/*
 * Anti-bootloop guard decision for `entry` using the session's mirrored
 * guard state (no new backend read; mirrors are authoritative per session).
 * NULL battery/usb hooks report unknown: battery 0 => "not low", usb 0 =>
 * omb_guard_next_action treats it as "no USB" and halts to SHUTDOWN (the
 * safe, battery-protecting choice when power state cannot be probed).
 */
static void picker_guard_decide(
    const struct omb_picker_session *s,
    const struct omb_entry          *entry,
    struct omb_guard_decision       *out)
{
    const struct omb_backend_ops *b = s->backend;
    unsigned threshold;
    unsigned batt_mv;
    unsigned low_mv;
    int usb;
    int has_rollback;

    threshold = (s->cfg.low_batt_threshold_mv > 0u)
                  ? (unsigned)s->cfg.low_batt_threshold_mv
                  : (unsigned)OMB_GUARD_LOW_BATT_MV;
    batt_mv    = (b->battery_mv != 0) ? b->battery_mv(b->ctx) : 0u;
    low_mv     = ((batt_mv > 0u) && (batt_mv < threshold)) ? batt_mv : 0u;
    usb        = (b->usb_present != 0) ? b->usb_present(b->ctx) : 0;
    has_rollback = (picker_resolve_rollback(s, entry) != 0) ? 1 : 0;

    /* Value-initialization from the return slot (sret): no struct-to-struct
     * assignment, hence no implicit libc memcpy in the freestanding object. */
    struct omb_guard_decision d = omb_guard_next_action(picker_guard_byte(s),
                                                        has_rollback, usb,
                                                        low_mv, threshold);
    /* Field-wise copy: never a struct-to-struct assignment (implicit libc
     * memcpy risk under -O2 in the freestanding object). */
    out->action     = d.action;
    out->write_byte = d.write_byte;
    out->next_byte  = d.next_byte;
    out->prev_count = d.prev_count;
}

static const struct omb_entry *picker_default_entry(
    const struct omb_picker_session *s)
{
    const struct omb_entry *e = 0;
    if (s->ctrl.default_id[0] != '\0') {
        e = picker_find_entry(s, s->ctrl.default_id);
    }
    if ((e == 0) && (s->manifest != 0)) {
        /* Spec 02 corrupt-cell / first-boot fallback ("回退到清单默认项"):
         * when the control mirror carries no usable default (empty id or an
         * unknown/disabled entry), fall back to the manifest boot.default. */
        e = picker_find_entry(s, s->manifest->boot.default_id);
    }
    return e;
}

/* ---- SDAM field reverse lookups (entry id -> writer request) ---- */

static int picker_sdam_once_req(
    const struct omb_sdam_mapping *m, const char *id, int *req_out)
{
    int i;
    if ((m == 0) || (req_out == 0)) {
        return -1;
    }
    if ((id == 0) || (id[0] == '\0')) {
        *req_out = OMB_REQ_ONCE_CLEAR;
        return 0;
    }
    for (i = 0; i < 4; i++) {
        const char *mapped = m->once_ids[i];
        if ((mapped != 0) && omb_streq_local(mapped, id)) {
            switch (i) {
            case OMB_ONCE_NONE:    *req_out = OMB_REQ_ONCE_CLEAR;  break;
            case OMB_ONCE_ANDROID: *req_out = OMB_REQ_ONCE_ANDROID; break;
            case OMB_ONCE_MACOS:   *req_out = OMB_REQ_ONCE_MACOS;  break;
            case OMB_ONCE_UBUNTU:  *req_out = OMB_REQ_ONCE_UBUNTU; break;
            default:               return -1;
            }
            return 0;
        }
    }
    return -1;
}

static int picker_sdam_default_req(
    const struct omb_sdam_mapping *m, const char *id, int *req_out)
{
    int i;
    if ((m == 0) || (req_out == 0)) {
        return -1;
    }
    if ((id == 0) || (id[0] == '\0')) {
        *req_out = OMB_REQ_DEFAULT_MACOS;
        return 0;
    }
    for (i = 0; i < 4; i++) {
        const char *mapped = m->default_ids[i];
        if ((mapped != 0) && omb_streq_local(mapped, id)) {
            switch (i) {
            case OMB_DEF_MACOS:   *req_out = OMB_REQ_DEFAULT_MACOS;   break;
            case OMB_DEF_ANDROID: *req_out = OMB_REQ_DEFAULT_ANDROID; break;
            case OMB_DEF_UBUNTU:  *req_out = OMB_REQ_DEFAULT_UBUNTU;  break;
            default:              return -1; /* WINDOWS_RESERVED window */
            }
            return 0;
        }
    }
    return -1;
}

/* Flavor-aware persist of a ONE_SHOT id (ANDROID action + set_next share it).
 * Central refused-cell gate: a foreign/corrupt control cell is NEVER written
 * by any caller (android action dispatch, set_next, ...). */
static enum omb_picker_status picker_write_once(
    struct omb_picker_session *s, const char *id)
{
    int req;
    int rc;
    if ((s == 0) || s->control_refused) {
        return OMB_PICK_ERR_POLICY;
    }
    if (s->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        if (picker_sdam_once_req(s->cfg.sdam, id, &req) != 0) {
            return OMB_PICK_ERR_POLICY;
        }
        rc = picker_sdam_apply_write(s, req);
        if (rc == -2) {
            return OMB_PICK_ERR_POLICY; /* foreign guard byte: never written */
        }
        if (rc != 0) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
        picker_mirror_id(s->ctrl.once_id, id);
        return OMB_PICK_OK;
    }
    if (ombc_v1_set_once(&s->ctrl, id) != OMBC_OK) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    if (picker_ctrl_write(s) != 0) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    return OMB_PICK_OK;
}

/* ---- Launch + fallback arming (shared by CONFIRM and countdown dispatch) ---- */

/* Full guard-aware dispatch (defined below picker_dispatch_auto, which
 * delegates ACTION entries to it at countdown expiry). */
static void picker_dispatch(struct omb_picker_session *s, const struct omb_entry *entry);

static void picker_launch(struct omb_picker_session *s, const struct omb_entry *target)
{
    const struct omb_backend_ops *b = s->backend;
    struct picker_state *st = picker_state_get(s);
    const struct omb_entry *rb;
    const struct omb_entry *def;
    int rc;

    if ((b->launch == 0) || (target == 0)) {
        rc = -1;
    } else {
        rc = b->launch(b->ctx, target);
    }

    /*
     * A launch dispatch (success or failure) supersedes any guard-halt or
     * pending guard byte armed at init: the user's explicit choice (or the
     * countdown winner) already took over this boot. The next boot session
     * re-arms from the persisted guard byte, so nothing is lost here — a
     * pre-armed HALT must NOT power-cycle the just-launched OS.
     */
    if (st != 0) {
        st->terminal_pending    = -1;
        st->terminal_guard_byte = (unsigned)PICKER_NO_GUARD_BYTE;
        st->guard_pending       = (unsigned)PICKER_NO_GUARD_BYTE;
    }

    if (rc == 0) {
        /* Success — or the backend never returns at all: terminal either way. */
        s->last_result = OMB_PR_LAUNCH_STARTED;
        s->dispatch_terminal = 1;
        return;
    }

    /*
     * Boot failure: the committed guard count persists, so guard escalation
     * continues naturally on the next boot/session. Within this session the
     * user may pick the fallback we focus here.
     */
    picker_banner(s, ((target != 0) && (target->title != 0))
                       ? target->title : k_banner_launch);
    s->last_result = OMB_PR_LAUNCH_FAILED;
    s->countdown_cancelled = 1;

    rb = picker_resolve_rollback(s, target);
    if ((rb != 0) && (rb != target)) {
        picker_focus_entry(s, rb);
    } else {
        def = picker_default_entry(s);
        if ((def != 0) && (def != target)) {
            picker_focus_entry(s, def);
        }
    }
}

/* Countdown / silent-fast-boot dispatch: commit the init-armed guard byte
 * first (guard write THEN launch), then launch the resolved auto target. */
static void picker_dispatch_auto(struct omb_picker_session *s)
{
    struct picker_state *st = picker_state_get(s);
    if (st == 0) {
        return;
    }
    /*
     * ACTION entries (android/fastboot/shutdown/reset/tools) never enroll in
     * the anti-bootloop guard — the core omb_entry_is_guarded() refuses them,
     * so guard_pending MUST be PICKER_NO_GUARD_BYTE here. Delegate to the
     * full action dispatch so a path-less entry is never handed to
     * backend->launch() at countdown expiry.
     */
    if ((st->auto_target != 0) &&
        (st->auto_target->type == OMB_ENTRY_ACTION))
    {
        picker_dispatch(s, st->auto_target);
        return;
    }
    if ((st->guard_pending != PICKER_NO_GUARD_BYTE) && !s->control_refused) {
        if (picker_guard_commit(s, st->guard_pending) != 0) {
            /* Anti-bootloop invariant: never launch without a committed guard. */
            picker_banner(s, k_banner_guard_commit);
            /* Do not hot-loop retrying the verified write on every poll:
             * stop the countdown and wait for user input instead. */
            s->countdown_cancelled   = 1;
            s->view.countdown_active = 0;
            picker_flush(s);
            return;
        }
        st->guard_pending = PICKER_NO_GUARD_BYTE;
    }
    picker_launch(s, st->auto_target);
    picker_flush(s);
}

/*
 * Terminal / bootable dispatch shared by CONFIRM and the countdown winner.
 * Guarded entries commit their guard byte BEFORE launch; unguarded OS
 * entries (e.g. Windows) are strict one-shots and never touch the guard or
 * get committed as a persistent default.
 */
static void picker_dispatch(struct omb_picker_session *s, const struct omb_entry *entry)
{
    const struct omb_backend_ops *b = s->backend;
    struct omb_guard_decision d;
    const struct omb_entry *target = entry;
    const struct omb_entry *rb;
    int commit_rc;

    if ((s == 0) || (entry == 0) || s->dispatch_terminal) {
        return;
    }

    if (entry->type == OMB_ENTRY_ACTION) {
        switch (entry->action) {
        case OMB_ACTION_SHUTDOWN:
            if (b->power_off != 0) {
                b->power_off(b->ctx);
            } else if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_SHUTDOWN_REQUESTED;
            s->dispatch_terminal = 1;
            break;
        case OMB_ACTION_FASTBOOT:
            if (b->enter_fastboot != 0) {
                b->enter_fastboot(b->ctx);
            } else if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_REBOOT_TO_FASTBOOT;
            s->dispatch_terminal = 1;
            break;
        case OMB_ACTION_RESET:
            if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_REBOOT_REQUESTED;
            s->dispatch_terminal = 1;
            break;
        case OMB_ACTION_ANDROID:
            /* One-shot: persist ONCE = id, verified, then reboot. A failed
             * control write must NOT reboot (state must stay consistent). */
            if (picker_write_once(s, entry->id) != OMB_PICK_OK) {
                picker_banner(s, k_banner_ctrl_write);
                picker_flush(s);
                return;
            }
            if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_REBOOT_REQUESTED;
            s->dispatch_terminal = 1;
            break;
        default: /* OMB_ACTION_TOOLS / OMB_ACTION_NONE: launch the path if any. */
            if ((entry->path != 0) && (entry->path[0] != '\0') && (b->launch != 0)) {
                picker_launch(s, entry);
            } else {
                picker_banner(s, k_banner_action_na);
            }
            break;
        }
        picker_flush(s);
        return;
    }

    if (omb_entry_is_guarded(entry) && !s->control_refused) {
        picker_guard_decide(s, entry, &d);
        switch (d.action) {
        case OMB_BG_NORMAL:
            commit_rc = d.write_byte ? picker_guard_commit(s, d.next_byte) : 0;
            if (commit_rc != 0) {
                picker_banner(s, k_banner_guard_commit);
                picker_flush(s);
                return; /* never launch without a committed guard */
            }
            break;
        case OMB_BG_ROLLBACK:
            commit_rc = d.write_byte ? picker_guard_commit(s, d.next_byte) : 0;
            if (commit_rc != 0) {
                picker_banner(s, k_banner_guard_commit);
                picker_flush(s);
                return;
            }
            rb = picker_resolve_rollback(s, entry);
            if (rb != 0) {
                target = rb; /* verified rollback entry wins this boot */
            }
            break;
        case OMB_BG_HALT_FASTBOOT:
            (void)picker_guard_commit(s, d.next_byte); /* best-effort; halt proceeds */
            if (b->enter_fastboot != 0) {
                b->enter_fastboot(b->ctx);
            } else if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_REBOOT_TO_FASTBOOT;
            s->dispatch_terminal = 1;
            picker_flush(s);
            return;
        case OMB_BG_HALT_SHUTDOWN:
            (void)picker_guard_commit(s, d.next_byte);
            if (b->power_off != 0) {
                b->power_off(b->ctx);
            } else if (b->reboot != 0) {
                b->reboot(b->ctx);
            }
            s->last_result = OMB_PR_SHUTDOWN_REQUESTED;
            s->dispatch_terminal = 1;
            picker_flush(s);
            return;
        case OMB_BG_FOREIGN_BYPASS:
        default:
            break; /* foreign guard byte: proceed, never write it */
        }
    }

    picker_launch(s, target);
    picker_flush(s);
}

/* ---- Init: Spec 03 focus priority + Spec 02 guard arming + countdown ---- */

enum omb_picker_status omb_picker_init(
    struct omb_picker_session      *session,
    const struct omb_picker_config *cfg,
    const struct omb_backend_ops   *backend,
    const struct omb_ui_ops        *ui)
{
    const struct omb_manifest *m;
    struct picker_state       *st;
    uint8_t                    raw[OMBC_V1_SIZE];
    unsigned                   once_f = (unsigned)OMB_ONCE_NONE;
    unsigned                   def_f  = (unsigned)OMB_DEF_MACOS;
    const struct omb_entry    *auto_target;
    struct omb_guard_decision  d;
    int32_t                    eff_sec;
    size_t                     i;
    int                        rc;

    if ((session == 0) || (cfg == 0) || (backend == 0)) {
        return OMB_PICK_ERR_ARG;
    }
    m = cfg->manifest;
    if ((m == 0) || (m->version != OMB_MANIFEST_VERSION)) {
        picker_init_fail(session);
        return OMB_PICK_ERR_NO_MANIFEST;
    }
    /* SDAM_V2 flavor requires the field -> entry-id mapping table. */
    if ((cfg->flavor == OMB_CTRL_FLAVOR_SDAM_V2) && (cfg->sdam == 0)) {
        picker_init_fail(session);
        return OMB_PICK_ERR_ARG;
    }

    st = picker_state_bind(session);
    if (st == 0) {
        /* Too many concurrently live sessions; also drop any stale slot. */
        picker_init_fail(session);
        return OMB_PICK_ERR_ARG;
    }

    session->manifest = m;
    session->backend  = backend;
    session->ui       = ui;
    omb_copy_local(&session->cfg, cfg, sizeof(session->cfg));
    if (session->cfg.low_batt_threshold_mv == 0u) {
        session->cfg.low_batt_threshold_mv = OMB_GUARD_LOW_BATT_MV;
    }
    /*
     * Countdown override semantics: cfg.countdown_sec >= 0 overrides
     * manifest boot.timeout_sec. Value 0 is meaningful (silent fast boot),
     * so "use manifest timeout" is expressed as a NEGATIVE cfg value only;
     * an explicit 0 is kept as an override.
     */

    /* Build the entry lists: enabled entries only; the main menu excludes
     * MAINTENANCE and TOOL roles, the full diagnostic menu includes all. */
    st->main_count = 0u;
    st->menu_count = 0u;
    for (i = 0u; i < m->entry_count; i++) {
        const struct omb_entry *e = &m->entries[i];
        if (!e->enabled) {
            continue;
        }
        if (st->menu_count < (size_t)OMB_PICKER_MAX_ENTRIES) {
            session->menu_entries[st->menu_count++] = e;
        }
        if ((e->role != OMB_ROLE_MAINTENANCE) && (e->role != OMB_ROLE_TOOL) &&
            (st->main_count < (size_t)OMB_PICKER_MAX_ENTRIES))
        {
            session->main_entries[st->main_count++] = e;
        }
    }
    if (st->menu_count == 0u) {
        picker_init_fail(session);
        return OMB_PICK_ERR_NO_ENTRIES;
    }

    session->view.entries          = session->main_entries;
    session->view.count            = st->main_count;
    session->view.focus            = 0u;
    session->view.full_menu        = 0;
    session->view.banner           = 0;
    session->view.countdown_active = 0;
    session->view.countdown_left_s = 0;
    session->countdown_cancelled   = 0;
    session->dispatch_terminal     = 0;
    session->have_deadline         = 0;
    session->deadline_ms           = 0u;
    session->last_poll_ms          = 0u;
    session->control_refused       = 0;
    session->sdam_flag             = 0u;
    session->sdam_guard            = 0u;
    session->last_result           = OMB_PR_RUNNING;
    ombc_v1_init(&session->ctrl);

    /* ---- Read control state through the backend, strictly refusing cells ---- */
    if (cfg->flavor == OMB_CTRL_FLAVOR_OMBC_V1) {
        rc = (backend->control_read != 0)
               ? backend->control_read(backend->ctx, raw) : -1;
        if (rc < 0) {
            picker_banner(session, k_banner_ctrl_unavail);
            session->control_refused = 1;
            ombc_v1_init(&session->ctrl); /* clean baseline; never written */
        } else {
            rc = ombc_v1_unpack(raw, &session->ctrl);
            if (rc != OMBC_OK) {
                /* Bad magic/version/CRC on a non-zero buffer: refuse, keep a
                 * clean baseline and NEVER write the corrupt cell back. */
                picker_banner(session, k_banner_ctrl_corrupt);
                session->control_refused = 1;
                ombc_v1_init(&session->ctrl);
            }
        }
    } else {
        uint8_t flag_byte = 0u;
        uint8_t guard_byte = 0u;
        rc = (backend->guard_read != 0)
               ? backend->guard_read(backend->ctx, &flag_byte, &guard_byte) : -1;
        if (rc < 0) {
            picker_banner(session, k_banner_ctrl_unavail);
            session->control_refused = 1;
            flag_byte  = 0u;
            guard_byte = 0u;
        } else if (!omb_bootflag_ours(flag_byte)) {
            picker_banner(session, k_banner_flag_foreign);
            session->control_refused = 1;
            /* Decode fails on a foreign byte: fail-safe once=NONE,
             * default=MACOS-equivalent; the foreign cell is never written. */
        } else if (omb_bootflag_decode(flag_byte, &once_f, &def_f) != 0) {
            once_f = (unsigned)OMB_ONCE_NONE;
            def_f  = (unsigned)OMB_DEF_MACOS;
        }
        session->sdam_flag  = flag_byte;
        session->sdam_guard = guard_byte;
        /* Mirror the decoded fields into the canonical ctrl block so the
         * rest of the state machine stays flavor-agnostic. */
        picker_mirror_id(session->ctrl.default_id, cfg->sdam->default_ids[def_f & 0x03u]);
        picker_mirror_id(session->ctrl.once_id,
                         (once_f == (unsigned)OMB_ONCE_NONE)
                           ? 0 : cfg->sdam->once_ids[once_f & 0x03u]);
    }

    /* ---- Atomically consume a pending ONE_SHOT (consume BEFORE any launch) ---- */
    if (session->ctrl.once_id[0] != '\0') {
        const struct omb_entry *e = picker_find_entry(session, session->ctrl.once_id);
        int write_failed = 0;
        /*
         * Write the cleared cell back FIRST, even if the target is missing or
         * disabled: stale ids must never persist across boots.
         */
        if (cfg->flavor == OMB_CTRL_FLAVOR_OMBC_V1) {
            char target_out[OMBC_V1_ID_MAX_BYTES + 1u];
            int  mutated = 0;
            (void)ombc_v1_consume_once(&session->ctrl, target_out, &mutated);
            if (mutated && (picker_ctrl_write(session) != 0)) {
                write_failed = 1;
            }
        } else {
            if (picker_sdam_apply_write(session, OMB_REQ_ONCE_CLEAR) != 0) {
                write_failed = 1;
            }
            picker_mirror_id(session->ctrl.once_id, 0);
        }
        if (write_failed) {
            picker_banner(session, k_banner_consume_fail);
            session->control_refused = 1;
            e = 0; /* do NOT launch the one-shot; fall back to default */
        } else if (e == 0) {
            picker_banner(session, k_banner_once_missing);
        }
        st->pending_once = e;
    }

    /* ---- Resolve the auto-boot target (Spec 03 §3.2 focus priority) ---- */
    if (st->pending_once != 0) {
        auto_target = st->pending_once; /* 1. one-shot winner */
    } else {
        auto_target = picker_default_entry(session); /* 2. persisted default */
        if ((auto_target == 0) && (st->main_count > 0u)) {
            auto_target = session->main_entries[0u]; /* 3. first detected OS */
        }
    }
    st->auto_target = auto_target;

    /* Header contract: initial focus resolves to the effective next-boot
     * target (one-shot winner -> guard escalation -> default -> first
     * enabled). picker_focus_entry is a no-op if the entry is not visible. */
    picker_focus_entry(session, auto_target);

    if (auto_target == 0) {
        /* 4. nothing bootable: focus Options-like first slot, no countdown,
         *    wait indefinitely for input (draw the frame and return OK). */
        session->view.focus    = 0u;
        session->last_result   = OMB_PR_IDLE_WAIT_INPUT;
        st->armed_sec          = -1;
        if ((ui != 0) && (ui->draw_frame != 0)) {
            ui->draw_frame(ui->ctx, &session->view);
        }
        return OMB_PICK_OK;
    }

    /* ---- Arm the anti-bootloop guard for the auto-booted guarded entry ---- */
    if (omb_entry_is_guarded(auto_target) && !session->control_refused) {
        picker_guard_decide(session, auto_target, &d);
        switch (d.action) {
        case OMB_BG_NORMAL:
            /* 0x51 commit happens at dispatch time in poll (guard write
             * THEN backend->launch); store the byte for that step. */
            st->guard_pending = d.write_byte ? d.next_byte
                                             : (unsigned)PICKER_NO_GUARD_BYTE;
            break;
        case OMB_BG_ROLLBACK: {
            const struct omb_entry *rb = picker_resolve_rollback(session, auto_target);
            if (rb != 0) {
                auto_target  = rb;
                st->auto_target = rb; /* switch the auto target to rollback */
            }
            st->guard_pending = d.write_byte ? d.next_byte /* 0x56 at dispatch */
                                             : (unsigned)PICKER_NO_GUARD_BYTE;
            break;
        }
        case OMB_BG_HALT_FASTBOOT:
            st->terminal_pending    = (int)OMB_PR_REBOOT_TO_FASTBOOT;
            st->terminal_guard_byte = d.next_byte; /* 0x58 committed at first poll */
            break;
        case OMB_BG_HALT_SHUTDOWN:
            st->terminal_pending    = (int)OMB_PR_SHUTDOWN_REQUESTED;
            st->terminal_guard_byte = d.next_byte;
            break;
        case OMB_BG_FOREIGN_BYPASS:
        default:
            st->guard_pending = (unsigned)PICKER_NO_GUARD_BYTE; /* never write */
            break;
        }
    } else {
        /* Unguarded auto target (e.g. Windows / Android action one-shot):
         * strict one-shot semantics, no guard interaction at all. */
        st->guard_pending = (unsigned)PICKER_NO_GUARD_BYTE;
    }

    /* ---- Arm the countdown (no clock is needed at init time) ---- */
    eff_sec = (session->cfg.countdown_sec >= 0) ? session->cfg.countdown_sec
                                                : m->boot.timeout_sec;
    if (st->terminal_pending != -1) {
        /* Terminal guard halt: no countdown, no UI interaction needed. */
        session->last_result = (enum omb_picker_result)st->terminal_pending;
    } else if (session->cfg.silent_fast_boot && (eff_sec == 0)) {
        /* Silent fast boot (Spec 03 §4, timeout==0): dispatch the auto target
         * at the first poll with zero extra delay. */
        st->silent_fast            = 1;
        st->armed_sec              = -1;
        session->countdown_cancelled = 1;
        session->view.countdown_active = 0;
        session->view.countdown_left_s = 0;
        session->last_result       = OMB_PR_RUNNING;
    } else if (eff_sec < 0) {
        st->armed_sec      = -1;
        session->last_result = OMB_PR_IDLE_WAIT_INPUT;
    } else {
        st->armed_sec      = eff_sec; /* deadline computed on first poll now_ms */
        session->view.countdown_left_s = (int)eff_sec;
        session->view.countdown_active = 1;
        session->last_result = OMB_PR_RUNNING;
    }

    if ((ui != 0) && (ui->draw_frame != 0)) {
        ui->draw_frame(ui->ctx, &session->view);
    }
    return OMB_PICK_OK;
}

/* ---- Input feed (Spec 03 §5: any mapped key stops the countdown forever) ---- */

void omb_picker_feed(
    struct omb_picker_session *session,
    enum omb_picker_event      event,
    uint32_t                   now_ms)
{
    struct picker_state *st;

    (void)now_ms;
    if (session == 0) {
        return;
    }
    st = picker_state_get(session);
    if ((st == 0) || session->dispatch_terminal) {
        return; /* terminal sessions ignore input; NONE is a no-op */
    }
    if (event == OMB_EVT_NONE) {
        return;
    }

    /*
     * First key stops: mapped navigation/confirm/back input events
     * permanently cancel the countdown (Spec 03 §4). OMB_EVT_TICK is the
     * frame tick, NOT a mapped input event, and must not cancel it — it
     * only drives the coalesced redraw below.
     */
    if (event != OMB_EVT_TICK) {
        session->countdown_cancelled   = 1;
        session->view.countdown_active = 0;
    }

    switch (event) {
    case OMB_EVT_PREV:
    case OMB_EVT_NEXT:
        if (session->view.count > 0u) {
            if (event == OMB_EVT_NEXT) {
                session->view.focus = (session->view.focus + 1u) % session->view.count;
            } else {
                session->view.focus = (session->view.focus + session->view.count - 1u)
                                      % session->view.count;
            }
            st->dirty = 1;
        }
        break;
    case OMB_EVT_BACK:
        /* Esc/Backspace: toggle the full diagnostic menu (main <-> full). */
        session->view.full_menu = session->view.full_menu ? 0 : 1;
        session->view.entries   = session->view.full_menu
                                    ? session->menu_entries : session->main_entries;
        session->view.count     = session->view.full_menu
                                    ? st->menu_count : st->main_count;
        session->view.focus     = 0u;
        st->dirty = 1;
        break;
    case OMB_EVT_CONFIRM:
        if ((session->view.count > 0u) && (session->view.focus < session->view.count)) {
            picker_dispatch(session, session->view.entries[session->view.focus]);
        }
        break;
    case OMB_EVT_TICK:
    default:
        break;
    }
    picker_flush(session);
}

/* ---- Poll: latch first clock, dispatch terminal halts, countdown, redraw ---- */

enum omb_picker_result omb_picker_poll(
    struct omb_picker_session *session,
    uint32_t                   now_ms)
{
    struct picker_state       *st;
    const struct omb_backend_ops *b;
    int32_t                    diff;
    int                        secs;

    if (session == 0) {
        return OMB_PR_RUNNING;
    }
    st = picker_state_get(session);
    if (st == 0) {
        return session->last_result;
    }
    b = session->backend;

    /*
     * Terminal first: a manual/auto launch already dispatched (CONFIRM
     * before the first poll) supersedes any guard-halt armed at init — it
     * must never power-cycle the just-launched OS.
     */
    if (session->dispatch_terminal) {
        return session->last_result; /* single dispatch: terminal forever */
    }

    if (!st->latched) {
        /* First poll: compute the deadline relative to this real clock. */
        st->latched = 1;
        session->last_poll_ms = now_ms;
        if ((st->armed_sec >= 0) && !session->countdown_cancelled) {
            session->deadline_ms = now_ms + (uint32_t)st->armed_sec * 1000u;
            session->have_deadline = 1;
        }
        if (st->terminal_pending != -1) {
            /* Guard-halt armed at init: commit 0x58, then the power action.
             * Terminal from here on — every later poll returns the same
             * result. */
            if (st->terminal_guard_byte != (unsigned)PICKER_NO_GUARD_BYTE) {
                (void)picker_guard_commit(session, st->terminal_guard_byte);
            }
            st->terminal_guard_byte = (unsigned)PICKER_NO_GUARD_BYTE;
            if ((enum omb_picker_result)st->terminal_pending ==
                OMB_PR_REBOOT_TO_FASTBOOT)
            {
                if (b->enter_fastboot != 0) {
                    b->enter_fastboot(b->ctx);
                } else if (b->reboot != 0) {
                    b->reboot(b->ctx);
                }
            } else {
                if (b->power_off != 0) {
                    b->power_off(b->ctx);
                } else if (b->reboot != 0) {
                    b->reboot(b->ctx);
                }
            }
            session->dispatch_terminal = 1;
            session->last_result = (enum omb_picker_result)st->terminal_pending;
            st->terminal_pending = -1;
            picker_flush(session);
            return session->last_result;
        }
        if (st->silent_fast) {
            /* Silent fast boot: immediate auto dispatch on the first poll. */
            st->silent_fast = 0;
            picker_dispatch_auto(session);
            return session->last_result;
        }
    }

    if (session->dispatch_terminal) {
        return session->last_result; /* single dispatch: terminal forever */
    }

    /* Countdown redraw: only mark dirty when the displayed value changes. */
    if (session->have_deadline && !session->countdown_cancelled) {
        diff = (int32_t)(session->deadline_ms - now_ms); /* wrap-safe */
        secs = (diff <= 0) ? 0 : (int)((diff + 999) / 1000); /* ceil, clamp >= 0 */
        session->view.countdown_active = 1;
        session->view.countdown_left_s = secs;
        if (secs != st->last_seconds) {
            st->last_seconds = secs;
            st->dirty = 1;
        }
    } else {
        session->view.countdown_active = 0;
    }
    picker_flush(session);

    /* Expiry: exactly one guard-aware dispatch of the auto target. */
    if (session->have_deadline && !session->countdown_cancelled &&
        !session->dispatch_terminal &&
        ((int32_t)(now_ms - session->deadline_ms) >= 0))
    {
        picker_dispatch_auto(session);
    }
    return session->last_result;
}

/* ---- Persisted control API (strict policy: refused cells are never written) ---- */

enum omb_picker_status omb_picker_set_next(
    struct omb_picker_session *session, const char *id)
{
    if ((session == 0) || (id == 0)) {
        return OMB_PICK_ERR_ARG;
    }
    if (session->control_refused) {
        return OMB_PICK_ERR_POLICY; /* foreign/corrupt cell: writes forbidden */
    }
    if (session->dispatch_terminal) {
        return OMB_PICK_ERR_ARG;
    }
    if (picker_find_entry(session, id) == 0) {
        return OMB_PICK_ERR_POLICY; /* unknown id or disabled entry */
    }
    return picker_write_once(session, id);
}

enum omb_picker_status omb_picker_set_default(
    struct omb_picker_session *session, const char *id)
{
    const struct omb_entry *e;
    int req;
    int rc;

    if ((session == 0) || (id == 0)) {
        return OMB_PICK_ERR_ARG;
    }
    if (session->control_refused) {
        return OMB_PICK_ERR_POLICY;
    }
    if (session->dispatch_terminal) {
        return OMB_PICK_ERR_ARG;
    }
    e = picker_find_entry(session, id);
    if (e == 0) {
        return OMB_PICK_ERR_POLICY;
    }

    /*
     * STRICT policy (mandated invariant): only enabled, PERSISTENT XNU/Linux/
     * EFI entries qualify as a persistent default. Unguarded OS entries
     * (Windows), action entries and ROLLBACK/MAINTENANCE/TOOL roles are
     * always refused — unguarded OSes remain strict one-shots.
     */
    if (!e->persistent) {
        return OMB_PICK_ERR_POLICY;
    }
    if ((e->type != OMB_ENTRY_XNU) && (e->type != OMB_ENTRY_LINUX) &&
        (e->type != OMB_ENTRY_EFI))
    {
        return OMB_PICK_ERR_POLICY;
    }
    if ((e->role == OMB_ROLE_ROLLBACK) || (e->role == OMB_ROLE_MAINTENANCE) ||
        (e->role == OMB_ROLE_TOOL))
    {
        return OMB_PICK_ERR_POLICY;
    }

    if (session->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        if (picker_sdam_default_req(session->cfg.sdam, id, &req) != 0) {
            return OMB_PICK_ERR_POLICY; /* unknown / reserved Windows window */
        }
        rc = picker_sdam_apply_write(session, req);
        if (rc == -2) {
            return OMB_PICK_ERR_POLICY; /* foreign guard byte: never written */
        }
        if (rc != 0) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
    } else {
        if (ombc_v1_set_default(&session->ctrl, id) != OMBC_OK) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
        if (picker_ctrl_write(session) != 0) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
    }
    picker_mirror_id(session->ctrl.default_id, id);
    return OMB_PICK_OK;
}

enum omb_picker_status omb_picker_clear_next(struct omb_picker_session *session)
{
    int rc;
    if (session == 0) {
        return OMB_PICK_ERR_ARG;
    }
    if (session->control_refused) {
        return OMB_PICK_ERR_POLICY;
    }
    if (session->dispatch_terminal) {
        return OMB_PICK_ERR_ARG;
    }

    if (session->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        rc = picker_sdam_apply_write(session, OMB_REQ_ONCE_CLEAR);
        if (rc == -2) {
            return OMB_PICK_ERR_POLICY; /* foreign guard byte: never written */
        }
        if (rc != 0) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
        picker_mirror_id(session->ctrl.once_id, 0);
        return OMB_PICK_OK;
    }
    if (ombc_v1_set_once(&session->ctrl, 0) != OMBC_OK) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    if (picker_ctrl_write(session) != 0) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    return OMB_PICK_OK;
}

enum omb_picker_status omb_picker_reset(struct omb_picker_session *session)
{
    int rc;
    if (session == 0) {
        return OMB_PICK_ERR_ARG;
    }
    if (session->control_refused) {
        return OMB_PICK_ERR_POLICY;
    }
    if (session->dispatch_terminal) {
        return OMB_PICK_ERR_ARG;
    }

    if (session->cfg.flavor == OMB_CTRL_FLAVOR_SDAM_V2) {
        rc = picker_sdam_apply_write(session, OMB_REQ_RESET);
        if (rc == -2) {
            return OMB_PICK_ERR_POLICY; /* foreign guard byte: never written */
        }
        if (rc != 0) {
            return OMB_PICK_ERR_CONTROL_IO;
        }
        picker_mirror_id(session->ctrl.once_id, 0);
        picker_mirror_id(session->ctrl.default_id,
                         session->cfg.sdam->default_ids[OMB_DEF_MACOS]);
        return OMB_PICK_OK;
    }

    /* Factory reset: ONCE = none, DEFAULT = manifest boot.default. */
    if (ombc_v1_reset(&session->ctrl) != OMBC_OK) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    if ((session->manifest->boot.default_id != 0) &&
        (ombc_v1_set_default(&session->ctrl,
                             session->manifest->boot.default_id) != OMBC_OK))
    {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    if (picker_ctrl_write(session) != 0) {
        return OMB_PICK_ERR_CONTROL_IO;
    }
    return OMB_PICK_OK;
}

/* ---- Resolved next-boot entry: one-shot winner, else persisted default ---- */

const struct omb_entry *omb_picker_effective_next(
    const struct omb_picker_session *session)
{
    const struct picker_state *st;
    if (session == 0) {
        return 0;
    }
    st = picker_state_find(session);
    if (st == 0) {
        return 0;
    }
    if (st->pending_once != 0) {
        return st->pending_once;
    }
    return picker_default_entry(session);
}

/* ---- Release the session's bookkeeping slot (see header docs) ---- */

void omb_picker_deinit(struct omb_picker_session *session)
{
    if (session == 0) {
        return;
    }
    picker_state_unbind(session);
    omb_zero_local(session, sizeof(*session));
}

