/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot C11 Host Conformance Test Suite + Parity Vector Emitter.
 *
 * Compiled under `-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined`.
 * Run with no arguments to execute all C11 assertions, or with
 * `--dump-parity-vectors` to emit JSON test vectors checked bit-for-bit
 * against Python `tools/bootctl_sim.py` by `tests/test_c_parity.py`.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "openmultiboot/bootflag.h"
#include "openmultiboot/bootguard.h"
#include "openmultiboot/manifest.h"
#include "openmultiboot/ombc_v1.h"

static void test_bootflag_exhaustive(void)
{
    unsigned v;
    int req;

    for (v = 0u; v < 256u; v++) {
        int is_v1 = ((v & 0xF8u) == 0xA0u) && ((v & 0x03u) != 0x03u);
        int is_v2 = (v & 0xF0u) == 0xE0u;
        int want_ours = (v == 0u) || is_v1 || is_v2;
        unsigned once_f = 99u, def_f = 99u;

        assert(omb_bootflag_ours(v) == want_ours);
        if (want_ours) {
            assert(omb_bootflag_decode(v, &once_f, &def_f) == 0);
            assert(once_f <= 3u);
            assert(def_f <= 3u);
        } else {
            assert(omb_bootflag_decode(v, &once_f, &def_f) == -1);
        }

        for (req = 1; req <= OMB_REQ_LAST; req++) {
            unsigned out = 0xAAu;
            int rc = omb_bootflag_apply(v, req, &out);
            if (!want_ours || req == OMB_REQ_ONCE_WINDOWS || req == OMB_REQ_DEFAULT_WINDOWS) {
                assert(rc == -1);
            } else {
                assert(rc == 0);
                assert(omb_bootflag_ours(out) == 1);
                /* v2 writers never emit 0xA0 family or 0xE0. */
                assert((out == 0x00u) || ((out & 0xF0u) == 0xE0u && out != 0xE0u));
            }
        }
    }

    /* Spot-check canonical v2 transitions */
    {
        unsigned out = 0u;
        assert(omb_bootflag_encode(OMB_ONCE_NONE, OMB_DEF_MACOS) == 0x00u);
        assert(omb_bootflag_apply(0x00u, OMB_REQ_ONCE_UBUNTU, &out) == 0 && out == 0xE3u);
        assert(omb_bootflag_apply(0xE8u, OMB_REQ_ONCE_ANDROID, &out) == 0 && out == 0xE9u);
        assert(omb_bootflag_apply(0xE9u, OMB_REQ_ONCE_CLEAR, &out) == 0 && out == 0xE8u);
        assert(omb_bootflag_apply(0xA4u, OMB_REQ_DEFAULT_MACOS, &out) == 0 && out == 0x00u);
    }
}

static void test_selector_and_decision_record(void)
{
    struct omb_sel_in in;
    struct omb_sel_out out;
    struct omb_decision_record rec;
    uint8_t raw[OMB_DECISION_RECORD_BYTES];
    enum omb_selector_target pref = OMB_TARGET_STOCK;

    /* Normal one-shot consume preserving default Ubuntu */
    memset(&in, 0, sizeof(in));
    in.can_run   = 1;
    in.have_uefi = 1;
    in.flag_ok   = 1;
    in.flag      = 0xE9u; /* default Ubuntu + once Android */
    out = omb_select(&in);
    assert(out.target == OMB_TARGET_ANDROID);
    assert(out.write_flag == 1);
    assert(out.new_flag == 0xE8u);
    assert(out.if_write_fails == OMB_TARGET_MACOS);

    /* Vol-up flip Ubuntu -> macOS */
    in.flag   = 0xE8u;
    in.key_up = 1;
    out = omb_select(&in);
    assert(out.target == OMB_TARGET_MACOS);
    assert(out.write_flag == 0);

    /* Decision record pack & freshness verification */
    rec.flag_read_ok = 1;
    rec.flag_read    = 0xE3u;
    rec.target       = OMB_TARGET_UBUNTU;
    rec.key_up       = 0;
    rec.key_down     = 0;
    rec.wrote_flag   = 1;
    rec.flag_now     = 0x00u;
    assert(omb_decision_record_pack(&rec, raw, sizeof(raw)) == 0);
    assert(omb_decision_record_resolve(raw, sizeof(raw), 0x00u, 1, &pref) == 0);
    assert(pref == OMB_TARGET_UBUNTU);
    /* Stale live flag must reject */
    assert(omb_decision_record_resolve(raw, sizeof(raw), 0xE4u, 1, &pref) == -1);
    /* Truncated buffer must reject */
    assert(omb_decision_record_resolve(raw, 24u, 0x00u, 1, &pref) == -1);
}

static void test_bootguard_fsm(void)
{
    unsigned v;
    unsigned cleared = 0xFFu;
    struct omb_guard_decision d;

    for (v = 0u; v < 256u; v++) {
        int want_ours = (v == 0x00u) || ((v & 0xF0u) == 0x50u);
        assert(omb_guard_ours(v) == want_ours);
        if (!want_ours) {
            d = omb_guard_next_action(v, 1, 1, 4000u, OMB_GUARD_LOW_BATT_MV);
            assert(d.action == OMB_BG_FOREIGN_BYPASS);
            assert(d.write_byte == 0);
            assert(d.next_byte == v);
            assert(omb_guard_clear(v, &cleared) == -1);
        }
    }

    /* Full 2-fail rollback -> halt -> manual power-on non-lockout */
    d = omb_guard_next_action(0x00u, 1, 1, 3950u, 3600u);
    assert(d.action == OMB_BG_NORMAL && d.write_byte == 1 && d.next_byte == 0x51u);

    d = omb_guard_next_action(0x51u, 1, 1, 3950u, 3600u);
    assert(d.action == OMB_BG_ROLLBACK && d.write_byte == 1 && d.next_byte == 0x56u);

    d = omb_guard_next_action(0x56u, 1, 1, 3950u, 3600u);
    assert(d.action == OMB_BG_HALT_FASTBOOT && d.write_byte == 1 && d.next_byte == 0x58u);

    /* Low battery overrides USB -> clean shutdown */
    d = omb_guard_next_action(0x56u, 1, 1, 3450u, 3600u);
    assert(d.action == OMB_BG_HALT_SHUTDOWN && d.write_byte == 1 && d.next_byte == 0x58u);

    /* 0x58 (count=0 | LAST_FAILED) allows next manual power-on */
    d = omb_guard_next_action(0x58u, 1, 0, 0u, 3600u);
    assert(d.action == OMB_BG_NORMAL && d.next_byte == 0x51u);

    /* Healthy disarm */
    assert(omb_guard_clear(0x56u, &cleared) == 0 && cleared == 0x00u);
}

static void test_ombc_v1_control_block(void)
{
    static const uint8_t crc_vec[] = "123456789";
    struct ombc_v1_block blk, dec;
    uint8_t raw[OMBC_V1_SIZE];
    char target[OMBC_V1_ID_MAX_BYTES + 1u];
    int mutated = 0;

    /* Standard IEEE 802.3 CRC-32 check vector */
    assert(ombc_crc32_ieee(crc_vec, 9u) == 0xCBF43926u);

    /* All-zero clean decode */
    memset(raw, 0, sizeof(raw));
    assert(ombc_v1_unpack(raw, &dec) == OMBC_OK);
    assert(dec.version == OMBC_V1_VERSION);
    assert(dec.once_id[0] == '\0' && dec.default_id[0] == '\0');

    /* Pack/unpack roundtrip + atomic consume */
    ombc_v1_init(&blk);
    blk.flags            = OMBC_V1_FLAG_USING_ROLLBACK;
    blk.generation       = 7u;
    blk.guard_fail_count = 1u;
    blk.guard_max_fails  = 2u;
    blk.last_error_code  = 0x1004u;
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    blk.generation = 7u; /* exact match for cross-language test vector */

    assert(ombc_v1_pack(&blk, raw) == OMBC_OK);
    assert(ombc_v1_unpack(raw, &dec) == OMBC_OK);
    assert(strcmp(dec.once_id, "ubuntu") == 0);
    assert(strcmp(dec.default_id, "macos") == 0);
    assert(dec.generation == 7u);
    assert(dec.last_error_code == 0x1004u);

    /* Bit flip must fail CRC */
    raw[20] ^= 0x01u;
    assert(ombc_v1_unpack(raw, &dec) == OMBC_ERR_CRC);
    raw[20] ^= 0x01u;

    /* Atomic consume_once */
    assert(ombc_v1_consume_once(&dec, target, &mutated) == OMBC_OK);
    assert(mutated == 1 && strcmp(target, "ubuntu") == 0);
    assert(dec.once_id[0] == '\0' && dec.generation == 8u);

    assert(ombc_v1_consume_once(&dec, target, &mutated) == OMBC_OK);
    assert(mutated == 0 && strcmp(target, "macos") == 0);
}

static void test_manifest_validation(void)
{
    struct omb_entry entries[3];
    struct omb_manifest m;

    assert(omb_path_is_safe("Payloads/darwin/kernel.macho"));
    assert(omb_path_is_safe("EFI\\Microsoft\\Boot\\bootmgfw.efi"));
    assert(!omb_path_is_safe("Payloads/../secret.bin"));
    assert(!omb_path_is_safe("C:\\EFI\\boot.efi"));
    assert(!omb_path_is_safe(""));

    memset(entries, 0, sizeof(entries));
    entries[0].id          = "macos";
    entries[0].title       = "macOS";
    entries[0].type        = OMB_ENTRY_XNU;
    entries[0].role        = OMB_ROLE_PRIMARY;
    entries[0].enabled     = true;
    entries[0].path        = "Payloads/darwin/kernel.macho";
    entries[0].persistent  = true;
    entries[0].guard       = OMB_GUARD_AUTO;
    entries[0].rollback_id = "macos-rollback";

    entries[1].id         = "macos-rollback";
    entries[1].title      = "macOS Rollback";
    entries[1].type       = OMB_ENTRY_XNU;
    entries[1].role       = OMB_ROLE_ROLLBACK;
    entries[1].enabled    = true;
    entries[1].path       = "Payloads/darwin/rollback/kernel.macho";
    entries[1].persistent = true;
    entries[1].guard      = OMB_GUARD_AUTO;

    entries[2].id         = "windows";
    entries[2].title      = "Windows";
    entries[2].type       = OMB_ENTRY_WINDOWS;
    entries[2].role       = OMB_ROLE_PRIMARY;
    entries[2].enabled    = true;
    entries[2].persistent = true;
    entries[2].guard      = OMB_GUARD_NEVER;

    assert(omb_entry_is_guarded(&entries[0]) == true);
    assert(omb_entry_is_guarded(&entries[2]) == false);

    memset(&m, 0, sizeof(m));
    m.version                  = 1u;
    m.boot.default_id          = "macos";
    m.boot.timeout_sec         = 6;
    m.boot.guard_timeout_sec   = 180u;
    m.boot.guard_max_fails     = 2u;
    m.boot.low_battery_mv      = 3600u;
    m.control.backend          = OMB_BACKEND_SDAM_V2;
    m.control.sdam_ppid        = 0x071u;
    m.control.flag_offset      = 0x49u;
    m.control.guard_offset     = 0x4Au;
    m.entries                  = entries;
    m.entry_count              = 3u;

    assert(omb_manifest_validate(&m) == OMB_MERR_OK);

    /* Negative: colliding SDAM offsets */
    m.control.guard_offset = 0x49u;
    assert(omb_manifest_validate(&m) == OMB_MERR_SDAM_OFFSET_COLLIDE);
    m.control.guard_offset = 0x4Au;

    /* Negative: guard timeout 1..59 refused */
    m.boot.guard_timeout_sec = 30u;
    assert(omb_manifest_validate(&m) == OMB_MERR_BAD_GUARD_TIMEOUT);
    m.boot.guard_timeout_sec = 180u;

    /* Negative: Windows forced guard refused */
    entries[2].guard = OMB_GUARD_ALWAYS;
    assert(omb_manifest_validate(&m) == OMB_MERR_WINDOWS_GUARD_ALWAYS);
}

static void print_hex(const uint8_t *buf, size_t len)
{
    size_t i;
    putchar('"');
    for (i = 0u; i < len; i++) {
        printf("%02x", buf[i]);
    }
    putchar('"');
}

static void dump_parity_vectors(void)
{
    unsigned v;
    int req;
    struct omb_decision_record rec;
    uint8_t rec_raw[OMB_DECISION_RECORD_BYTES];
    struct ombc_v1_block blk;
    uint8_t gcb_raw[OMBC_V1_SIZE];

    printf("{\n");

    /* 1. All 256 bootflag ownership + decode + apply(1..10) */
    printf("  \"bootflag\": [\n");
    for (v = 0u; v < 256u; v++) {
        unsigned o = 0u, d = 0u;
        int ours = omb_bootflag_ours(v);
        int dec_rc = omb_bootflag_decode(v, &o, &d);
        printf("    {\"v\":%u,\"ours\":%d,\"dec_rc\":%d,\"once\":%u,\"def\":%u,\"apply\":[",
               v, ours, dec_rc, o, d);
        for (req = 1; req <= OMB_REQ_LAST; req++) {
            unsigned out = 0u;
            int rc = omb_bootflag_apply(v, req, &out);
            printf("%s%d", (req > 1) ? "," : "", (rc == 0) ? (int)out : -1);
        }
        printf("]}%s\n", (v < 255u) ? "," : "");
    }
    printf("  ],\n");

    /* 2. All 256 guard bytes across (rb=0/1, usb=0/1, batt=0/3450/3600) */
    printf("  \"guard\": [\n");
    for (v = 0u; v < 256u; v++) {
        struct omb_guard_decision d_usb_rb = omb_guard_next_action(v, 1, 1, 3950u, 3600u);
        struct omb_guard_decision d_low    = omb_guard_next_action(v, 1, 1, 3450u, 3600u);
        struct omb_guard_decision d_norb   = omb_guard_next_action(v, 0, 0, 0u, 3600u);
        printf("    {\"v\":%u,\"ours\":%d,\"usb_rb\":[%d,%d,%u],\"low\":[%d,%d,%u],\"norb\":[%d,%d,%u]}%s\n",
               v, omb_guard_ours(v),
               (int)d_usb_rb.action, d_usb_rb.write_byte, d_usb_rb.next_byte,
               (int)d_low.action, d_low.write_byte, d_low.next_byte,
               (int)d_norb.action, d_norb.write_byte, d_norb.next_byte,
               (v < 255u) ? "," : "");
    }
    printf("  ],\n");

    /* 3. Canonical 48-byte Decision Record hex */
    rec.flag_read_ok = 1;
    rec.flag_read    = 0xE3u;
    rec.target       = OMB_TARGET_UBUNTU;
    rec.key_up       = 0;
    rec.key_down     = 0;
    rec.wrote_flag   = 1;
    rec.flag_now     = 0x00u;
    assert(omb_decision_record_pack(&rec, rec_raw, sizeof(rec_raw)) == 0);
    printf("  \"decision_record_hex\": ");
    print_hex(rec_raw, sizeof(rec_raw));
    printf(",\n");

    /* 4. Canonical 64-byte OMBCv1 Control Block hex */
    ombc_v1_init(&blk);
    blk.flags            = OMBC_V1_FLAG_USING_ROLLBACK;
    blk.generation       = 7u;
    blk.guard_fail_count = 1u;
    blk.guard_max_fails  = 2u;
    blk.last_error_code  = 0x1004u;
    assert(ombc_v1_set_default(&blk, "macos") == OMBC_OK);
    assert(ombc_v1_set_once(&blk, "ubuntu") == OMBC_OK);
    blk.generation = 7u;
    assert(ombc_v1_pack(&blk, gcb_raw) == OMBC_OK);
    printf("  \"ombc_v1_hex\": ");
    print_hex(gcb_raw, sizeof(gcb_raw));
    printf("\n}\n");
}

int main(int argc, char **argv)
{
    if ((argc == 2) && (strcmp(argv[1], "--dump-parity-vectors") == 0)) {
        dump_parity_vectors();
        return 0;
    }

    test_bootflag_exhaustive();
    test_selector_and_decision_record();
    test_bootguard_fsm();
    test_ombc_v1_control_block();
    test_manifest_validation();

    printf("C11 core conformance tests: ALL PASS\n");
    return 0;
}
