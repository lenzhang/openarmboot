/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Phase 4 (WP3) — `picker-sim`: host-side C11 simulator around
 * OpenArmBootPickerLib for scripted end-to-end (E2E) conformance use.
 *
 * The picker state machine itself stays strictly freestanding; this harness
 * supplies the OAB_BACKEND_OPS / OAB_UI_OPS vtables (libc allowed here only:
 * the backend hooks are thin and faithful), a fixed in-memory 4-entry
 * manifest and a deterministic fake clock (zero sleeps, zero threads).
 *
 * Every terminal state prints exactly ONE event line plus a final
 * `result=<name>` line; every verified control/guard write prints one
 * `event=control_write` (esp-file) or `event=guard_write ...` (sdam) line.
 *
 * Exit codes (host-tool contract, documented in docs/E2E-SIM.md):
 *   0 = terminal state reached cleanly (launch / reboot / shutdown / fastboot)
 *   1 = usage error or unusable manifest/session (picker ARG/no-manifest/no-entries)
 *   2 = session ended without a terminal state (running / idle)
 *   3 = picker policy refusal (OAB_PICK_ERR_POLICY)
 *   4 = boot failure reported by the launch hook (--fail-launch, launch_failed)
 *   5 = control read-back verification / control I/O failure (ERR_CONTROL_IO)
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openarmboot/bootflag.h"
#include "openarmboot/bootguard.h"
#include "openarmboot/manifest.h"
#include "openarmboot/oabc_v1.h"

#include "../edk2/OpenArmBootPkg/Include/Library/OpenArmBootPickerLib.h"
#include "../boards/raspberrypi-cm5/oab_cm5_profile.h"

/* ---- Simulator exit codes ---- */

enum sim_exit {
    SIM_EXIT_OK            = 0,
    SIM_EXIT_USAGE         = 1,
    SIM_EXIT_NO_TERMINAL   = 2,
    SIM_EXIT_POLICY        = 3,
    SIM_EXIT_LAUNCH_FAILED = 4,
    SIM_EXIT_CONTROL_IO    = 5
};

enum sim_backend {
    BE_ESP_FILE = 0, /* real 64-byte OABCv1 file, read-back verified  */
    BE_SDAM     = 1  /* in-memory SDAM v2 (flag 0x49 + guard 0x4A)    */
};

/* ---- Fixed in-memory 4-entry manifest (Spec 01 types) ----
 * macos   : persistent XNU, AUTO-guarded (enrolled)
 * ubuntu  : persistent Linux, AUTO-guarded (enrolled)
 * windows : persistent Windows, never guarded (strict one-shot)
 * android : ACTION entry (once-write + reboot), never guarded
 */
static const struct oab_entry g_entries[] = {
    { "macos", "macOS", OAB_ENTRY_XNU, OAB_ROLE_PRIMARY, true,
      "Payloads/darwin/kernel.macho", 0, 0, "Payloads/darwin/kernel.macho.adt", 0,
      OAB_ACTION_NONE, true, OAB_GUARD_AUTO, 0 },
    { "ubuntu", "Ubuntu", OAB_ENTRY_LINUX, OAB_ROLE_PRIMARY, true,
      "Payloads/linux/Image", 0, 0, 0, 0,
      OAB_ACTION_NONE, true, OAB_GUARD_AUTO, 0 },
    { "windows", "Windows", OAB_ENTRY_WINDOWS, OAB_ROLE_PRIMARY, true,
      "EFI/Microsoft/Boot/bootmgfw.efi", 0, 0, 0, 0,
      OAB_ACTION_NONE, true, OAB_GUARD_NEVER, 0 },
    { "android", "Android", OAB_ENTRY_ACTION, OAB_ROLE_PRIMARY, true,
      0, 0, 0, 0, 0,
      OAB_ACTION_ANDROID, false, OAB_GUARD_AUTO, 0 }
};

#define G_ENTRY_COUNT (sizeof(g_entries) / sizeof(g_entries[0]))

/* Preset ids applied through the picker API after init, before polling. */
static const char *g_pending_once;
static const char *g_pending_default;

static struct oab_manifest g_manifest = {
    OAB_MANIFEST_VERSION,
    { "macos", 5, OAB_PICKER_TEXT, false, 180u, 2u, 3600u },
    { OAB_BACKEND_UEFI_NVRAM, 0x071u, 0x49u, 0x4Au, 0 },
    g_entries,
    G_ENTRY_COUNT
};

/* SDAM v2 field -> manifest entry-id mapping (mirrors the Spec 02 fields). */
static const struct oab_sdam_mapping g_sdam_map = {
    { 0, "android", "macos", "ubuntu" },      /* indexed by enum oab_once_field    */
    { "macos", "android", "ubuntu", 0 }       /* indexed by enum oab_default_field */
};

/* ---- Simulator context shared by the backend hooks ---- */

struct sim_ctx {
    enum sim_backend backend;
    const char      *state_file;    /* esp-file path (NULL = never used)  */
    uint8_t          flag_byte;     /* SDAM 0x49 mock byte                */
    uint8_t          guard_byte;    /* SDAM 0x4A mock byte                */
    unsigned         battery_mv;    /* injected battery voltage (0 = ?)   */
    int              usb_present;   /* injected USB detection             */
    const struct oab_picker_session *session; /* for reboot-id lookup     */
    const struct oab_entry *launched;         /* last entry handed to launch */
    int              fail_launch_left;        /* --fail-launch knob       */
};

static struct sim_ctx     g_ctx;
static struct oab_picker_session g_session;

/* ---- esp-file hooks: raw 64-byte file, missing = zeroed baseline ---- */

static int sim_control_read(void *ctx, uint8_t raw[OABC_V1_SIZE])
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;
    FILE *fp;
    size_t n;

    fp = fopen(c->state_file, "rb");
    if (fp == NULL) {
        if (errno == ENOENT) {
            memset(raw, 0, OABC_V1_SIZE); /* fresh baseline */
            return 0;
        }
        return -1;
    }
    n = fread(raw, 1, OABC_V1_SIZE, fp);
    fclose(fp);
    while (n < OABC_V1_SIZE) {
        raw[n++] = 0u; /* short file: zero pad (garbage -> unpack refuses) */
    }
    return 0;
}

static int sim_control_write_verified(void *ctx, const uint8_t raw[OABC_V1_SIZE])
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;
    uint8_t back[OABC_V1_SIZE];
    FILE *fp;

    fp = fopen(c->state_file, "wb");
    if (fp == NULL) {
        return -1;
    }
    if ((fwrite(raw, 1, OABC_V1_SIZE, fp) != OABC_V1_SIZE) || (fflush(fp) != 0)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    /* Mandatory read-back verification, same policy as armbootctl. */
    fp = fopen(c->state_file, "rb");
    if (fp == NULL) {
        return -1;
    }
    if (fread(back, 1, OABC_V1_SIZE, fp) != OABC_V1_SIZE) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    if (memcmp(raw, back, OABC_V1_SIZE) != 0) {
        return -1;
    }
    printf("event=control_write\n");
    return 0;
}

/* ---- SDAM v2 hooks: in-memory mock bytes ---- */

static int sim_guard_read(void *ctx, uint8_t *flag_byte, uint8_t *guard_byte)
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;
    *flag_byte  = c->flag_byte;
    *guard_byte = c->guard_byte;
    return 0;
}

static int sim_guard_write_verified(void *ctx, uint8_t flag_byte, uint8_t guard_byte)
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;
    c->flag_byte  = flag_byte;  /* storage reflects the verified write */
    c->guard_byte = guard_byte;
    printf("event=guard_write flag=0x%02x guard=0x%02x\n",
           (unsigned)flag_byte, (unsigned)guard_byte);
    return 0;
}

/* ---- Power / battery / launch hooks ---- */

static unsigned sim_battery_mv(void *ctx)
{
    return ((struct sim_ctx *)ctx)->battery_mv;
}

static int sim_usb_present(void *ctx)
{
    return ((struct sim_ctx *)ctx)->usb_present;
}

static void sim_power_off(void *ctx)
{
    (void)ctx;
    printf("event=power_off\n");
}

static void sim_reboot(void *ctx)
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;
    const struct oab_entry *e;
    const char *id = "unknown";

    /* ONCE id just written by the android one-shot dispatch wins; otherwise
     * fall back to the resolved effective next boot. */
    if ((c->session != 0) && (c->session->ctrl.once_id[0] != '\0')) {
        id = c->session->ctrl.once_id;
    } else {
        e = oab_picker_effective_next(c->session);
        if ((e != 0) && (e->id != 0)) {
            id = e->id;
        }
    }
    printf("event=reboot id=%s\n", id);
}

static void sim_enter_fastboot(void *ctx)
{
    (void)ctx;
    printf("event=fastboot\n");
}

static int sim_launch(void *ctx, const struct oab_entry *entry)
{
    struct sim_ctx *c = (struct sim_ctx *)ctx;

    c->launched = entry;
    if (c->fail_launch_left > 0) {
        c->fail_launch_left--;   /* fails exactly this one boot */
        return -1;               /* report boot failure -> picker arms fallback */
    }
    return 0;                    /* launch started (terminal) */
}

static struct oab_backend_ops g_backend_ops = {
    .ctx                    = NULL, /* set to &g_ctx in main */
    .control_read           = sim_control_read,
    .control_write_verified = sim_control_write_verified,
    .guard_read             = sim_guard_read,
    .guard_write_verified   = sim_guard_write_verified,
    .battery_mv             = sim_battery_mv,
    .usb_present            = sim_usb_present,
    .power_off              = sim_power_off,
    .reboot                 = sim_reboot,
    .enter_fastboot         = sim_enter_fastboot,
    .launch                 = sim_launch,
    .payload_available      = NULL  /* trust the manifest */
};

/* ---- UI hooks: banner lines only (frames stay quiet) ---- */

static void sim_banner(void *ctx, const char *msg)
{
    (void)ctx;
    if (msg != 0) {
        printf("banner=%s\n", msg);
    }
}

static const struct oab_ui_ops g_ui_ops = {
    .ctx        = &g_ctx,
    .draw_frame = NULL,
    .banner     = sim_banner
};

/* ---- CLI helpers ---- */

static int parse_byte(const char *s, unsigned *out)
{
    char *end = NULL;
    unsigned long v;

    errno = 0;
    v = strtoul(s, &end, 0);
    if ((errno != 0) || (end == s) || (*end != '\0') || (v > 0xFFul)) {
        return -1;
    }
    *out = (unsigned)v;
    return 0;
}

static int parse_ms(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long v;

    errno = 0;
    v = strtoul(s, &end, 0);
    if ((errno != 0) || (end == s) || (*end != '\0') || (v > 0xFFFFFFFFul)) {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

static const struct oab_entry *entry_by_id(const char *id)
{
    size_t i;

    if (id == 0) {
        return 0;
    }
    for (i = 0u; i < g_manifest.entry_count; i++) {
        if (strcmp(g_manifest.entries[i].id, id) == 0) {
            return &g_manifest.entries[i];
        }
    }
    return 0;
}

static void print_usage(void)
{
    fprintf(stderr,
            "Usage: picker-sim [options]\n"
            "  --cm5                 select the Raspberry Pi CM5 profile (first option)\n"
            "  --backend esp-file --state-file PATH | --backend sdam [--mock-flag HEX] [--mock-guard HEX]\n"
            "  --default ID          manifest boot.default (default macos)\n"
            "  --auto ID             auto-boot ID at countdown expiry (= manifest boot.default override)\n"
            "  --timeout SEC         countdown override; 0 = silent immediate; <0 = manifest timeout\n"
            "  --once ID             preset ONCE via oab_picker_set_next before polling\n"
            "  --set-default ID      preset DEFAULT via oab_picker_set_default before polling\n"
            "  --script \"prev,next,confirm:ID,wait:1500,...\"   deterministic scripted input\n"
            "  --battery-mv MV       injected battery voltage for the guard\n"
            "  --usb                 injected USB presence for the guard\n"
            "  --fail-launch         next launch() returns failure (launch_failed path)\n"
            "  -h, --help            this help\n"
            "Script tokens: prev | next | back | tick | wait:MS | confirm:ID\n"
            "Event lines: event=launch id=<id> | event=launch_failed id=<id> | event=reboot id=<id> |\n"
            "             event=power_off | event=fastboot | event=idle | event=control_write |\n"
            "             event=guard_write flag=0x.. guard=0x.. | banner=<text> | result=<name>\n");
}

/* Map a picker status code to a simulator exit code + one error line. */
static int picker_status_exit(enum oab_picker_status st)
{
    switch (st) {
    case OAB_PICK_ERR_POLICY:     printf("error=policy\n");         return SIM_EXIT_POLICY;
    case OAB_PICK_ERR_CONTROL_IO: printf("error=control_io\n");     return SIM_EXIT_CONTROL_IO;
    case OAB_PICK_ERR_NO_MANIFEST:printf("error=no_manifest\n");    return SIM_EXIT_USAGE;
    case OAB_PICK_ERR_NO_ENTRIES: printf("error=no_entries\n");     return SIM_EXIT_USAGE;
    case OAB_PICK_ERR_ARG:        printf("error=arg\n");            return SIM_EXIT_USAGE;
    default:                      printf("error=unknown\n");        return SIM_EXIT_USAGE;
    }
}

static const char *result_name(enum oab_picker_result r)
{
    switch (r) {
    case OAB_PR_LAUNCH_STARTED:     return "launch";
    case OAB_PR_LAUNCH_FAILED:      return "launch_failed";
    case OAB_PR_REBOOT_REQUESTED:   return "reboot";
    case OAB_PR_SHUTDOWN_REQUESTED: return "shutdown";
    case OAB_PR_REBOOT_TO_FASTBOOT: return "fastboot";
    case OAB_PR_IDLE_WAIT_INPUT:    return "idle";
    case OAB_PR_RUNNING:
    default:                        return "running";
    }
}

/* Terminal states reached cleanly exit 0; boot failure 4; no terminal 2. */
static int result_exit(enum oab_picker_result r)
{
    switch (r) {
    case OAB_PR_LAUNCH_STARTED:
    case OAB_PR_REBOOT_REQUESTED:
    case OAB_PR_SHUTDOWN_REQUESTED:
    case OAB_PR_REBOOT_TO_FASTBOOT:
        return SIM_EXIT_OK;
    case OAB_PR_LAUNCH_FAILED:
        return SIM_EXIT_LAUNCH_FAILED;
    default:
        return SIM_EXIT_NO_TERMINAL;
    }
}

/* Move the visible-menu focus to `id` with PREV/NEXT, feeding at `now_ms`. */
static void focus_and_confirm(struct oab_picker_session *s,
                              const char *id, uint32_t now_ms)
{
    size_t count = s->view.count;
    size_t target = 0u;
    size_t i;
    size_t steps_next;
    size_t steps_prev;
    size_t k;

    if (count == 0u) {
        return;
    }
    for (i = 0u; i < count; i++) {
        if (strcmp(s->view.entries[i]->id, id) == 0) {
            target = i;
            break;
        }
    }
    if (target >= count) {
        return; /* not visible: confirm whatever is focused anyway */
    }
    steps_next = (target + count - s->view.focus) % count;
    steps_prev = (s->view.focus + count - target) % count;
    if (steps_next <= steps_prev) {
        for (k = 0u; k < steps_next; k++) {
            now_ms += 100u;
            oab_picker_feed(s, OAB_EVT_NEXT, now_ms);
        }
    } else {
        for (k = 0u; k < steps_prev; k++) {
            now_ms += 100u;
            oab_picker_feed(s, OAB_EVT_PREV, now_ms);
        }
    }
    oab_picker_feed(s, OAB_EVT_CONFIRM, now_ms + 100u);
}

/* Apply one --script token; returns 0 on success, -1 on bad token. */
static int run_script_token(struct oab_picker_session *s,
                            const char *token,
                            uint32_t *now_ms,
                            enum oab_picker_result *r)
{
    if (strcmp(token, "prev") == 0) {
        *now_ms += 100u;
        oab_picker_feed(s, OAB_EVT_PREV, *now_ms);
    } else if (strcmp(token, "next") == 0) {
        *now_ms += 100u;
        oab_picker_feed(s, OAB_EVT_NEXT, *now_ms);
    } else if (strcmp(token, "back") == 0) {
        *now_ms += 100u;
        oab_picker_feed(s, OAB_EVT_BACK, *now_ms);
    } else if (strcmp(token, "tick") == 0) {
        *now_ms += 100u;
        oab_picker_feed(s, OAB_EVT_TICK, *now_ms);
    } else if (strncmp(token, "wait:", 5) == 0) {
        uint32_t ms;
        if (parse_ms(token + 5, &ms) != 0) {
            return -1;
        }
        *now_ms += ms;
    } else if (strncmp(token, "confirm:", 8) == 0) {
        if (entry_by_id(token + 8) == 0) {
            return -1;
        }
        focus_and_confirm(s, token + 8, *now_ms);
        *now_ms += 200u;
    } else {
        return -1;
    }
    *r = oab_picker_poll(s, *now_ms);
    return 0;
}

int main(int argc, char **argv)
{
    struct oab_picker_config cfg;
    enum oab_picker_status st;
    enum oab_picker_result r;
    const char *script = NULL;
    int countdown_sec = -1;      /* <0 = use manifest boot.timeout_sec */
    int first_arg = 1;
    int i;

    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.backend = BE_ESP_FILE; /* default: honest file-backed control */

    if (argc > 1 && strcmp(argv[1], "--cm5") == 0) {
        g_manifest = oab_cm5_manifest;
        first_arg = 2;
    }
    for (i = first_arg; i < argc; i++) {
        if (strcmp(argv[i], "--backend") == 0 && (i + 1 < argc)) {
            const char *b = argv[++i];
            if (strcmp(b, "esp-file") == 0) {
                g_ctx.backend = BE_ESP_FILE;
            } else if ((strcmp(b, "sdam") == 0) || (strcmp(b, "sdam-v2") == 0) ||
                       (strcmp(b, "mock") == 0)) {
                g_ctx.backend = BE_SDAM;
            } else {
                fprintf(stderr, "picker-sim: unsupported backend '%s'\n", b);
                return SIM_EXIT_USAGE;
            }
        } else if (strcmp(argv[i], "--state-file") == 0 && (i + 1 < argc)) {
            g_ctx.state_file = argv[++i];
        } else if (strcmp(argv[i], "--mock-flag") == 0 && (i + 1 < argc)) {
            unsigned v;
            if ((parse_byte(argv[++i], &v) != 0)) {
                fprintf(stderr, "picker-sim: invalid --mock-flag\n");
                return SIM_EXIT_USAGE;
            }
            g_ctx.flag_byte = (uint8_t)v;
        } else if (strcmp(argv[i], "--mock-guard") == 0 && (i + 1 < argc)) {
            unsigned v;
            if ((parse_byte(argv[++i], &v) != 0)) {
                fprintf(stderr, "picker-sim: invalid --mock-guard\n");
                return SIM_EXIT_USAGE;
            }
            g_ctx.guard_byte = (uint8_t)v;
        } else if (strcmp(argv[i], "--default") == 0 && (i + 1 < argc)) {
            const struct oab_entry *e = entry_by_id(argv[++i]);
            if (e == 0) {
                fprintf(stderr, "picker-sim: unknown --default id '%s'\n", argv[i]);
                return SIM_EXIT_USAGE;
            }
            g_manifest.boot.default_id = e->id;
        } else if (strcmp(argv[i], "--auto") == 0 && (i + 1 < argc)) {
            const struct oab_entry *e = entry_by_id(argv[++i]);
            if (e == 0) {
                fprintf(stderr, "picker-sim: unknown --auto id '%s'\n", argv[i]);
                return SIM_EXIT_USAGE;
            }
            g_manifest.boot.default_id = e->id; /* auto target = manifest default */
        } else if (strcmp(argv[i], "--timeout") == 0 && (i + 1 < argc)) {
            countdown_sec = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--once") == 0 && (i + 1 < argc)) {
            const struct oab_entry *e = entry_by_id(argv[++i]);
            if (e == 0) {
                fprintf(stderr, "picker-sim: unknown --once id '%s'\n", argv[i]);
                return SIM_EXIT_USAGE;
            }
            g_pending_once = e->id;
        } else if (strcmp(argv[i], "--set-default") == 0 && (i + 1 < argc)) {
            const struct oab_entry *e = entry_by_id(argv[++i]);
            if (e == 0) {
                fprintf(stderr, "picker-sim: unknown --set-default id '%s'\n", argv[i]);
                return SIM_EXIT_USAGE;
            }
            g_pending_default = e->id;
        } else if (strcmp(argv[i], "--script") == 0 && (i + 1 < argc)) {
            script = argv[++i];
        } else if (strcmp(argv[i], "--battery-mv") == 0 && (i + 1 < argc)) {
            char *end = NULL;
            unsigned long v;
            errno = 0;
            v = strtoul(argv[++i], &end, 0);
            if ((errno != 0) || (end == argv[i]) || (*end != '\0')) {
                fprintf(stderr, "picker-sim: invalid --battery-mv\n");
                return SIM_EXIT_USAGE;
            }
            g_ctx.battery_mv = (unsigned)v;
        } else if (strcmp(argv[i], "--usb") == 0) {
            g_ctx.usb_present = 1;
        } else if (strcmp(argv[i], "--fail-launch") == 0) {
            g_ctx.fail_launch_left = 1;
        } else if ((strcmp(argv[i], "-h") == 0) || (strcmp(argv[i], "--help") == 0)) {
            print_usage();
            return SIM_EXIT_OK;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "picker-sim: unknown option '%s'\n", argv[i]);
            return SIM_EXIT_USAGE;
        } else {
            fprintf(stderr, "picker-sim: unexpected argument '%s'\n", argv[i]);
            return SIM_EXIT_USAGE;
        }
    }

    if ((g_ctx.backend == BE_ESP_FILE) && (g_ctx.state_file == NULL)) {
        fprintf(stderr, "picker-sim: --backend esp-file requires --state-file PATH\n");
        return SIM_EXIT_USAGE;
    }

    /* Keep the manifest control backend consistent with the chosen flavor. */
    if (g_ctx.backend == BE_SDAM) {
        if (first_arg == 2) {
            fprintf(stderr, "picker-sim: CM5 uses the esp-file backend\n");
            return SIM_EXIT_USAGE;
        }
        g_manifest.control.backend     = OAB_BACKEND_SDAM_V2;
        g_manifest.control.flag_offset = 0x49u;
        g_manifest.control.guard_offset = 0x4Au;
    }

    if (oab_manifest_validate(&g_manifest) != OAB_MERR_OK) {
        printf("error=manifest_invalid\n");
        return SIM_EXIT_USAGE;
    }

    memset(&cfg, 0, sizeof(cfg));
    cfg.manifest              = &g_manifest;
    cfg.flavor                = (g_ctx.backend == BE_SDAM) ? OAB_CTRL_FLAVOR_SDAM_V2
                                                           : OAB_CTRL_FLAVOR_OABC_V1;
    cfg.sdam                  = (g_ctx.backend == BE_SDAM) ? &g_sdam_map : 0;
    cfg.countdown_sec         = countdown_sec; /* <0: manifest timeout wins; 0: silent */
    cfg.low_batt_threshold_mv = 0u;            /* 0 -> OAB_GUARD_LOW_BATT_MV (3600) */
    cfg.silent_fast_boot      = (countdown_sec == 0) ? 1 : 0;
    g_backend_ops.ctx         = &g_ctx;
    g_ctx.session             = &g_session;

    st = oab_picker_init(&g_session, &cfg, &g_backend_ops, &g_ui_ops);
    if (st != OAB_PICK_OK) {
        return picker_status_exit(st);
    }

    /* Preset control storage through the picker API BEFORE polling. */
    if (g_pending_once != 0) {
        st = oab_picker_set_next(&g_session, g_pending_once);
        if (st != OAB_PICK_OK) {
            return picker_status_exit(st);
        }
    }
    if (g_pending_default != 0) {
        st = oab_picker_set_default(&g_session, g_pending_default);
        if (st != OAB_PICK_OK) {
            return picker_status_exit(st);
        }
    }

    /* Deterministic fake clock: first poll latches the countdown deadline. */
    {
        uint32_t now = 0u;
        r = oab_picker_poll(&g_session, now);

        if ((script != 0) && (r == OAB_PR_RUNNING)) {
            char *copy = strdup(script);
            char *tok;
            if (copy == 0) {
                return SIM_EXIT_USAGE;
            }
            for (tok = strtok(copy, ","); tok != 0; tok = strtok(0, ",")) {
                if (run_script_token(&g_session, tok, &now, &r) != 0) {
                    fprintf(stderr, "picker-sim: bad script token '%s'\n", tok);
                    free(copy);
                    return SIM_EXIT_USAGE;
                }
                if (g_session.dispatch_terminal) {
                    break; /* terminal sessions ignore further input */
                }
            }
            free(copy);
        }

        /* No input given (or only ticks/waits): drive the countdown to expiry
         * so the auto target boots exactly like a real silent picker. */
        if ((r == OAB_PR_RUNNING) && !g_session.dispatch_terminal) {
            int eff_sec = (countdown_sec >= 0) ? countdown_sec
                                               : (int)g_manifest.boot.timeout_sec;
            uint32_t jump = (eff_sec > 0) ? ((uint32_t)eff_sec * 1000u) : 0u;
            now += jump + 1000u;
            r = oab_picker_poll(&g_session, now);
        }
    }

    switch (r) {
    case OAB_PR_LAUNCH_STARTED:
        printf("event=launch id=%s\n",
               ((g_ctx.launched != 0) && (g_ctx.launched->id != 0))
                   ? g_ctx.launched->id : "unknown");
        break;
    case OAB_PR_LAUNCH_FAILED:
        printf("event=launch_failed id=%s\n",
               ((g_ctx.launched != 0) && (g_ctx.launched->id != 0))
                   ? g_ctx.launched->id : "unknown");
        break;
    case OAB_PR_IDLE_WAIT_INPUT:
        printf("event=idle\n");
        break;
    default:
        break; /* reboot / power_off / fastboot lines were printed by the hooks */
    }
    printf("result=%s\n", result_name(r));
    return result_exit(r);
}
