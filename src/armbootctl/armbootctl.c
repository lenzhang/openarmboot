/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenArmBoot Spec 04 Reference CLI — `armbootctl` (C11).
 *
 * Implements the Spec 04 cross-OS switcher contract over:
 *   - `sdam-v2` / `mock`: 1-byte Boot Flag (0x49) + 1-byte Health Guard (0x4A)
 *   - `esp-file`:         64-byte OABCv1 Control Block file with IEEE CRC-32
 *                         and mandatory read-back verification after write
 *
 * Standard exit codes (Spec 04 §2.3):
 *   0 = success (including read-back verify)
 *   1 = argument / usage error
 *   2 = backend I/O error
 *   3 = policy refusal (foreign byte, reserved Windows request, corrupt CRC)
 *   4 = permission / write gate denied
 *   5 = read-back verification mismatch
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openarmboot/bootflag.h"
#include "openarmboot/bootguard.h"
#include "openarmboot/manifest.h"
#include "openarmboot/oabc_v1.h"

enum cli_exit {
    EXIT_OK             = 0,
    EXIT_ARG_ERR        = 1,
    EXIT_IO_ERR         = 2,
    EXIT_REFUSED        = 3,
    EXIT_PERM_DENIED    = 4,
    EXIT_VERIFY_MISMATCH = 5
};

enum cli_backend {
    BE_SDAM_MOCK = 0,
    BE_ESP_FILE  = 1
};

struct cli_opts {
    enum cli_backend backend;
    const char      *state_file;
    unsigned         mock_flag;
    unsigned         mock_guard;
    bool             json;
    bool             dry_run;
    bool             has_rollback;
    bool             usb_present;
    unsigned         battery_mv;
};

static const char *once_name(unsigned o)
{
    switch (o) {
    case OAB_ONCE_NONE:    return "none";
    case OAB_ONCE_ANDROID: return "android";
    case OAB_ONCE_MACOS:   return "macos";
    case OAB_ONCE_UBUNTU:  return "ubuntu";
    default:               return "unknown";
    }
}

static const char *def_name(unsigned d)
{
    switch (d) {
    case OAB_DEF_MACOS:            return "macos";
    case OAB_DEF_ANDROID:          return "android";
    case OAB_DEF_UBUNTU:           return "ubuntu";
    case OAB_DEF_WINDOWS_RESERVED: return "windows-reserved";
    default:                       return "unknown";
    }
}

static const char *guard_state_name(unsigned g)
{
    if (!oab_guard_ours(g)) {
        return "foreign";
    }
    if (g == 0x00u) {
        return "clean";
    }
    if (oab_guard_flags(g) & OAB_GUARD_FLAG_LAST_FAIL) {
        return "last_failed";
    }
    if (oab_guard_flags(g) & OAB_GUARD_FLAG_ROLLBACK) {
        return "armed_rollback";
    }
    return "armed_primary";
}

static int parse_u32(const char *s, unsigned *out)
{
    char *end = NULL;
    unsigned long v;
    if ((s == NULL) || (*s == '\0')) {
        return -1;
    }
    errno = 0;
    v = strtoul(s, &end, 0);
    if ((errno != 0) || (end == s) || (*end != '\0') || (v > 0xFFFFFFFFul)) {
        return -1;
    }
    *out = (unsigned)v;
    return 0;
}

static int read_esp_file(const char *path, struct oabc_v1_block *blk)
{
    uint8_t raw[OABC_V1_SIZE];
    FILE *fp = fopen(path, "rb");
    size_t n;
    int rc;

    if (fp == NULL) {
        if (errno == ENOENT) {
            oabc_v1_init(blk);
            return EXIT_OK;
        }
        return EXIT_IO_ERR;
    }
    n = fread(raw, 1, OABC_V1_SIZE, fp);
    fclose(fp);
    if (n != OABC_V1_SIZE) {
        return EXIT_REFUSED;
    }
    rc = oabc_v1_unpack(raw, blk);
    if (rc != OABC_OK) {
        return EXIT_REFUSED;
    }
    return EXIT_OK;
}

static int write_and_verify_esp_file(const char *path, const struct oabc_v1_block *blk)
{
    uint8_t want[OABC_V1_SIZE];
    uint8_t back[OABC_V1_SIZE];
    FILE *fp;

    if (oabc_v1_pack(blk, want) != OABC_OK) {
        return EXIT_ARG_ERR;
    }
    fp = fopen(path, "wb");
    if (fp == NULL) {
        return (errno == EACCES || errno == EPERM) ? EXIT_PERM_DENIED : EXIT_IO_ERR;
    }
    if ((fwrite(want, 1, OABC_V1_SIZE, fp) != OABC_V1_SIZE) || (fflush(fp) != 0)) {
        fclose(fp);
        return EXIT_IO_ERR;
    }
    fclose(fp);

    /* Mandatory read-back verification (Spec 02 §2.1 & Spec 04 §2.3). */
    fp = fopen(path, "rb");
    if (fp == NULL) {
        return EXIT_IO_ERR;
    }
    if (fread(back, 1, OABC_V1_SIZE, fp) != OABC_V1_SIZE) {
        fclose(fp);
        return EXIT_VERIFY_MISMATCH;
    }
    fclose(fp);
    if (memcmp(want, back, OABC_V1_SIZE) != 0) {
        return EXIT_VERIFY_MISMATCH;
    }
    return EXIT_OK;
}

static void print_sdam_status(const struct cli_opts *opts, unsigned flag_b, unsigned guard_b)
{
    int f_owned = oab_bootflag_ours(flag_b);
    int g_owned = oab_guard_ours(guard_b);
    unsigned once_f = 0u, def_f = 0u;
    const char *eff = "macos";

    if (f_owned) {
        (void)oab_bootflag_decode(flag_b, &once_f, &def_f);
        if (once_f != OAB_ONCE_NONE) {
            eff = once_name(once_f);
        } else if (def_f == OAB_DEF_ANDROID) {
            eff = "android";
        } else if (def_f == OAB_DEF_UBUNTU) {
            eff = "ubuntu";
        } else {
            eff = "macos";
        }
    }

    if (opts->json) {
        printf(
            "{\n"
            "  \"schema_version\": 1,\n"
            "  \"backend\": \"sdam-v2\",\n"
            "  \"dry_run\": %s,\n"
            "  \"control\": {\n"
            "    \"owned\": %s,\n"
            "    \"raw_hex\": \"0x%02x\",\n"
            "    \"default\": \"%s\",\n"
            "    \"once\": \"%s\",\n"
            "    \"effective_next\": \"%s\"\n"
            "  },\n"
            "  \"guard\": {\n"
            "    \"owned\": %s,\n"
            "    \"raw_hex\": \"0x%02x\",\n"
            "    \"state\": \"%s\",\n"
            "    \"fail_count\": %u,\n"
            "    \"using_rollback\": %s,\n"
            "    \"last_failed\": %s\n"
            "  }\n"
            "}\n",
            opts->dry_run ? "true" : "false",
            f_owned ? "true" : "false",
            flag_b & 0xFFu,
            f_owned ? def_name(def_f) : "foreign",
            f_owned ? once_name(once_f) : "foreign",
            eff,
            g_owned ? "true" : "false",
            guard_b & 0xFFu,
            guard_state_name(guard_b),
            oab_guard_count(guard_b),
            (oab_guard_flags(guard_b) & OAB_GUARD_FLAG_ROLLBACK) ? "true" : "false",
            (oab_guard_flags(guard_b) & OAB_GUARD_FLAG_LAST_FAIL) ? "true" : "false");
    } else {
        printf("backend=sdam-v2 flag=0x%02x (owned=%s default=%s once=%s next=%s) "
               "guard=0x%02x (state=%s fails=%u)\n",
               flag_b & 0xFFu,
               f_owned ? "yes" : "no",
               f_owned ? def_name(def_f) : "foreign",
               f_owned ? once_name(once_f) : "foreign",
               eff,
               guard_b & 0xFFu,
               guard_state_name(guard_b),
               oab_guard_count(guard_b));
    }
}

static void print_esp_status(const struct cli_opts *opts, const struct oabc_v1_block *blk)
{
    const char *once_s = blk->once_id[0] ? blk->once_id : "none";
    const char *def_s  = blk->default_id[0] ? blk->default_id : "manifest-default";
    const char *eff_s  = blk->once_id[0] ? blk->once_id : def_s;
    const char *gstate = "clean";

    if (blk->flags & OABC_V1_FLAG_LAST_FAILED) {
        gstate = "last_failed";
    } else if (blk->flags & OABC_V1_FLAG_USING_ROLLBACK) {
        gstate = "armed_rollback";
    } else if (blk->guard_fail_count > 0u) {
        gstate = "armed_primary";
    }

    if (opts->json) {
        printf(
            "{\n"
            "  \"schema_version\": 1,\n"
            "  \"backend\": \"esp-file\",\n"
            "  \"dry_run\": %s,\n"
            "  \"control\": {\n"
            "    \"owned\": true,\n"
            "    \"generation\": %u,\n"
            "    \"default\": \"%s\",\n"
            "    \"once\": \"%s\",\n"
            "    \"effective_next\": \"%s\"\n"
            "  },\n"
            "  \"guard\": {\n"
            "    \"owned\": true,\n"
            "    \"state\": \"%s\",\n"
            "    \"fail_count\": %u,\n"
            "    \"max_fails\": %u,\n"
            "    \"using_rollback\": %s,\n"
            "    \"last_failed\": %s\n"
            "  }\n"
            "}\n",
            opts->dry_run ? "true" : "false",
            blk->generation,
            def_s,
            once_s,
            eff_s,
            gstate,
            blk->guard_fail_count,
            blk->guard_max_fails,
            (blk->flags & OABC_V1_FLAG_USING_ROLLBACK) ? "true" : "false",
            (blk->flags & OABC_V1_FLAG_LAST_FAILED) ? "true" : "false");
    } else {
        printf("backend=esp-file gen=%u default=%s once=%s next=%s guard=%s fails=%u/%u\n",
               blk->generation, def_s, once_s, eff_s, gstate,
               blk->guard_fail_count, blk->guard_max_fails);
    }
}

static int sdam_target_to_req(const char *cmd, const char *target)
{
    if (strcmp(cmd, "clear-next") == 0) {
        return OAB_REQ_ONCE_CLEAR;
    }
    if (strcmp(cmd, "reset") == 0) {
        return OAB_REQ_RESET;
    }
    if (target == NULL) {
        return -1;
    }
    if (strcmp(cmd, "next") == 0) {
        if (strcmp(target, "android") == 0) { return OAB_REQ_ONCE_ANDROID; }
        if (strcmp(target, "macos") == 0)   { return OAB_REQ_ONCE_MACOS; }
        if (strcmp(target, "ubuntu") == 0)  { return OAB_REQ_ONCE_UBUNTU; }
        if (strcmp(target, "windows") == 0) { return OAB_REQ_ONCE_WINDOWS; }
    } else if (strcmp(cmd, "default") == 0) {
        if (strcmp(target, "android") == 0) { return OAB_REQ_DEFAULT_ANDROID; }
        if (strcmp(target, "macos") == 0)   { return OAB_REQ_DEFAULT_MACOS; }
        if (strcmp(target, "ubuntu") == 0)  { return OAB_REQ_DEFAULT_UBUNTU; }
        if (strcmp(target, "windows") == 0) { return OAB_REQ_DEFAULT_WINDOWS; }
    }
    return -1;
}

static void print_usage(void)
{
    fprintf(stderr,
            "Usage: armbootctl [options] <command> [arg]\n"
            "Options:\n"
            "  --backend sdam-v2|esp-file|mock  Select control backend (default: sdam-v2)\n"
            "  --state-file PATH                OABCv1 64B file for esp-file backend\n"
            "  --mock-byte BYTE                 Synthetic SDAM 0x49 byte (default: 0x00)\n"
            "  --mock-guard BYTE                Synthetic SDAM 0x4A byte (default: 0x00)\n"
            "  --has-rollback / --usb           Guard-step simulation inputs\n"
            "  --battery-mv MV                  Battery voltage in mV (default: 0)\n"
            "  --dry-run                        Compute outcome without writing storage\n"
            "  --json                           Emit Spec 04 structured JSON\n"
            "Commands:\n"
            "  status | guard-status | next <id> | default <id> | clear-next | reset |\n"
            "  guard-step | health-confirm\n");
}

int main(int argc, char **argv)
{
    struct cli_opts opts;
    const char *cmd = NULL;
    const char *arg = NULL;
    int i;

    memset(&opts, 0, sizeof(opts));
    opts.backend = BE_SDAM_MOCK;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            opts.json = true;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            opts.dry_run = true;
        } else if (strcmp(argv[i], "--has-rollback") == 0) {
            opts.has_rollback = true;
        } else if (strcmp(argv[i], "--usb") == 0) {
            opts.usb_present = true;
        } else if (strcmp(argv[i], "--backend") == 0 && (i + 1 < argc)) {
            const char *b = argv[++i];
            if (strcmp(b, "sdam-v2") == 0 || strcmp(b, "mock") == 0) {
                opts.backend = BE_SDAM_MOCK;
            } else if (strcmp(b, "esp-file") == 0) {
                opts.backend = BE_ESP_FILE;
            } else {
                fprintf(stderr, "armbootctl: unsupported backend '%s'\n", b);
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(argv[i], "--state-file") == 0 && (i + 1 < argc)) {
            opts.state_file = argv[++i];
        } else if (strcmp(argv[i], "--mock-byte") == 0 && (i + 1 < argc)) {
            if ((parse_u32(argv[++i], &opts.mock_flag) != 0) || (opts.mock_flag > 0xFFu)) {
                fprintf(stderr, "armbootctl: invalid --mock-byte\n");
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(argv[i], "--mock-guard") == 0 && (i + 1 < argc)) {
            if ((parse_u32(argv[++i], &opts.mock_guard) != 0) || (opts.mock_guard > 0xFFu)) {
                fprintf(stderr, "armbootctl: invalid --mock-guard\n");
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(argv[i], "--battery-mv") == 0 && (i + 1 < argc)) {
            if (parse_u32(argv[++i], &opts.battery_mv) != 0) {
                fprintf(stderr, "armbootctl: invalid --battery-mv\n");
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage();
            return EXIT_OK;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "armbootctl: unknown option '%s'\n", argv[i]);
            return EXIT_ARG_ERR;
        } else if (cmd == NULL) {
            cmd = argv[i];
        } else if (arg == NULL) {
            arg = argv[i];
        } else {
            fprintf(stderr, "armbootctl: unexpected extra argument '%s'\n", argv[i]);
            return EXIT_ARG_ERR;
        }
    }

    if (cmd == NULL) {
        print_usage();
        return EXIT_ARG_ERR;
    }

    if (opts.backend == BE_ESP_FILE) {
        struct oabc_v1_block blk;
        int rc;

        if (opts.state_file == NULL) {
            fprintf(stderr, "armbootctl: --backend esp-file requires --state-file PATH\n");
            return EXIT_ARG_ERR;
        }
        rc = read_esp_file(opts.state_file, &blk);
        if (rc != EXIT_OK) {
            if (opts.json) {
                printf("{\"schema_version\":1,\"ok\":false,\"error\":\"corrupt_or_unreadable_esp_control\"}\n");
            } else {
                fprintf(stderr, "armbootctl: cannot read valid OABCv1 block from %s\n", opts.state_file);
            }
            return rc;
        }

        if (strcmp(cmd, "status") == 0 || strcmp(cmd, "guard-status") == 0) {
            print_esp_status(&opts, &blk);
            return EXIT_OK;
        }
        if (strcmp(cmd, "next") == 0) {
            if (arg == NULL) {
                return EXIT_ARG_ERR;
            }
            if (oabc_v1_set_once(&blk, arg) != OABC_OK) {
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(cmd, "default") == 0) {
            if (arg == NULL) {
                return EXIT_ARG_ERR;
            }
            if (oabc_v1_set_default(&blk, arg) != OABC_OK) {
                return EXIT_ARG_ERR;
            }
        } else if (strcmp(cmd, "clear-next") == 0) {
            (void)oabc_v1_set_once(&blk, "");
        } else if (strcmp(cmd, "reset") == 0) {
            (void)oabc_v1_reset(&blk);
        } else if (strcmp(cmd, "health-confirm") == 0) {
            blk.guard_fail_count = 0u;
            blk.flags &= (uint16_t)~(OABC_V1_FLAG_USING_ROLLBACK | OABC_V1_FLAG_LAST_FAILED);
            blk.generation += 1u;
        } else {
            fprintf(stderr, "armbootctl: unsupported command '%s' for esp-file\n", cmd);
            return EXIT_ARG_ERR;
        }

        if (!opts.dry_run) {
            rc = write_and_verify_esp_file(opts.state_file, &blk);
            if (rc != EXIT_OK) {
                return rc;
            }
        }
        print_esp_status(&opts, &blk);
        return EXIT_OK;
    }

    /* SDAM v2 / mock backend */
    if (strcmp(cmd, "status") == 0 || strcmp(cmd, "guard-status") == 0) {
        print_sdam_status(&opts, opts.mock_flag, opts.mock_guard);
        return EXIT_OK;
    }

    if (strcmp(cmd, "next") == 0 || strcmp(cmd, "default") == 0 ||
        strcmp(cmd, "clear-next") == 0 || strcmp(cmd, "reset") == 0)
    {
        unsigned new_flag = 0u;
        int req = sdam_target_to_req(cmd, arg);
        if (req < 0) {
            fprintf(stderr, "armbootctl: invalid target for '%s'\n", cmd);
            return EXIT_ARG_ERR;
        }
        if (oab_bootflag_apply(opts.mock_flag, req, &new_flag) != 0) {
            if (opts.json) {
                printf("{\"schema_version\":1,\"ok\":false,\"error\":\"refused_foreign_or_reserved\"}\n");
            } else {
                fprintf(stderr, "armbootctl: request refused (foreign byte or reserved target)\n");
            }
            return EXIT_REFUSED;
        }
        print_sdam_status(&opts, new_flag, opts.mock_guard);
        return EXIT_OK;
    }

    if (strcmp(cmd, "health-confirm") == 0) {
        unsigned cleared = 0u;
        if (oab_guard_clear(opts.mock_guard, &cleared) != 0) {
            if (opts.json) {
                printf("{\"schema_version\":1,\"ok\":false,\"error\":\"foreign_guard_byte_refused\"}\n");
            } else {
                fprintf(stderr, "armbootctl: foreign guard byte 0x%02x refused\n", opts.mock_guard);
            }
            return EXIT_REFUSED;
        }
        print_sdam_status(&opts, opts.mock_flag, cleared);
        return EXIT_OK;
    }

    if (strcmp(cmd, "guard-step") == 0) {
        struct oab_guard_decision d = oab_guard_next_action(
            opts.mock_guard,
            opts.has_rollback ? 1 : 0,
            opts.usb_present ? 1 : 0,
            opts.battery_mv,
            OAB_GUARD_LOW_BATT_MV);
        if (opts.json) {
            printf(
                "{\n"
                "  \"schema_version\": 1,\n"
                "  \"action\": \"%s\",\n"
                "  \"write_byte\": %s,\n"
                "  \"prev_hex\": \"0x%02x\",\n"
                "  \"next_hex\": \"0x%02x\",\n"
                "  \"prev_count\": %u\n"
                "}\n",
                oab_guard_action_name((int)d.action),
                d.write_byte ? "true" : "false",
                opts.mock_guard & 0xFFu,
                d.next_byte & 0xFFu,
                d.prev_count);
        } else {
            printf("action=%s write=%s 0x%02x -> 0x%02x\n",
                   oab_guard_action_name((int)d.action),
                   d.write_byte ? "yes" : "no",
                   opts.mock_guard & 0xFFu,
                   d.next_byte & 0xFFu);
        }
        return EXIT_OK;
    }

    fprintf(stderr, "armbootctl: unknown command '%s'\n", cmd);
    return EXIT_ARG_ERR;
}
