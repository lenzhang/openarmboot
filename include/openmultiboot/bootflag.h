/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * OpenMultiBoot Spec 02 Profile A — PMIC SDAM v2 Boot Flag Codec (C11 Freestanding).
 *
 * Pure freestanding C11, zero library calls, zero dynamic allocation: safe for
 * pre-UEFI selectors (EL1, MMU off), UEFI DXE/BDS firmware, OS kernel modules,
 * and host conformance tests.
 *
 * Storage cell (reference Qualcomm profile):
 *   PMIC SID 0 SDAM 0x7100 (PPID 0x071), byte offset 0x49.
 *
 * Encoding v2 (100% backward-compatible with frozen v1 input):
 *   0x00            baseline: ONCE=NONE, DEFAULT=MACOS (canonical clean state)
 *   0xA0 | bits     frozen v1 input family (honoured read-only, never emitted):
 *                   (v & 0xF8) == 0xA0 && (v & 0x03) != 0x03
 *                   0xA3 and 0xA7 (both ONCE bits set) remain foreign
 *   0xE0 | bits     active v2 family emitted by all writers:
 *                   bits 1:0 ONCE    (0=none, 1=android, 2=macos, 3=ubuntu)
 *                   bits 3:2 DEFAULT (0=macos, 1=android, 2=ubuntu, 3=windows reserved)
 *                   (ONCE=0, DEFAULT=0) canonicalizes to 0x00
 *   anything else   foreign: never written by any writer; selector fails safe to MACOS
 */
#ifndef OPENMULTIBOOT_BOOTFLAG_H
#define OPENMULTIBOOT_BOOTFLAG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMB_BOOTFLAG_DEFAULT_PPID       0x071u
#define OMB_BOOTFLAG_DEFAULT_OFFSET     0x49u

#define OMB_BOOTFLAG_MAGIC_V1           0xA0u
#define OMB_BOOTFLAG_MAGIC_V1_MASK      0xF8u
#define OMB_BOOTFLAG_V1_ONCE_ANDROID    0x01u
#define OMB_BOOTFLAG_V1_ONCE_MACOS      0x02u
#define OMB_BOOTFLAG_V1_DEFAULT_ANDROID 0x04u
#define OMB_BOOTFLAG_ONCE_MASK          0x03u

#define OMB_BOOTFLAG_MAGIC_V2           0xE0u
#define OMB_BOOTFLAG_MAGIC_V2_MASK      0xF0u
#define OMB_BOOTFLAG_ONCE_SHIFT         0u
#define OMB_BOOTFLAG_DEF_SHIFT          2u
#define OMB_BOOTFLAG_DEF_MASK           0x0Cu

/* v2 ONCE field values (bits 1:0). */
enum omb_once_field {
    OMB_ONCE_NONE    = 0u,
    OMB_ONCE_ANDROID = 1u,
    OMB_ONCE_MACOS   = 2u,
    OMB_ONCE_UBUNTU  = 3u
};

/* v2 DEFAULT field values (bits 3:2). MACOS is 0 so clean baseline stores 0x00. */
enum omb_default_field {
    OMB_DEF_MACOS            = 0u,
    OMB_DEF_ANDROID          = 1u,
    OMB_DEF_UBUNTU           = 2u,
    OMB_DEF_WINDOWS_RESERVED = 3u
};

/* Pre-OS selector resolved boot target. */
enum omb_selector_target {
    OMB_TARGET_STOCK    = 0,
    OMB_TARGET_ANDROID  = 1,
    OMB_TARGET_MACOS    = 2,
    OMB_TARGET_FASTBOOT = 3,
    OMB_TARGET_UBUNTU   = 4
};

/* Writer request IDs (Spec 02 §3.2). */
enum omb_bootflag_req {
    OMB_REQ_ONCE_ANDROID    = 1,
    OMB_REQ_ONCE_MACOS      = 2,
    OMB_REQ_ONCE_CLEAR      = 3,
    OMB_REQ_DEFAULT_ANDROID = 4,
    OMB_REQ_DEFAULT_MACOS   = 5,
    OMB_REQ_RESET           = 6,
    OMB_REQ_ONCE_UBUNTU     = 7,
    OMB_REQ_DEFAULT_UBUNTU  = 8,
    OMB_REQ_ONCE_WINDOWS    = 9,   /* reserved: MUST be refused */
    OMB_REQ_DEFAULT_WINDOWS = 10   /* reserved: MUST be refused */
};

#define OMB_REQ_LAST OMB_REQ_DEFAULT_WINDOWS

/* Pre-OS selector inputs collected before decision. */
struct omb_sel_in {
    int      can_run;         /* expected privilege/MMU state */
    int      bootmode_stock;  /* recovery or off-mode charging */
    int      have_uefi;       /* UEFI payload present */
    int      key_down;        /* Volume-Down held (debounced) */
    int      key_up;          /* Volume-Up held (debounced) */
    int      flag_ok;         /* SDAM flag byte read succeeded */
    unsigned flag;            /* SDAM flag byte value (0..255) */
};

/* Pre-OS selector output decision. */
struct omb_sel_out {
    enum omb_selector_target target;
    int                      write_flag;     /* 1 = must consume ONCE before jump */
    unsigned                 new_flag;       /* value to write when write_flag == 1 */
    enum omb_selector_target if_write_fails; /* fallback target if write/read-back fails */
};

/* Returns 1 when `v` is 0x00 baseline, active v2 (0xE0..0xEF), or valid frozen v1. */
static inline int omb_bootflag_ours(unsigned v)
{
    if (v == 0u) {
        return 1;
    }
    if (v > 0xFFu) {
        return 0;
    }
    if ((v & OMB_BOOTFLAG_MAGIC_V2_MASK) == OMB_BOOTFLAG_MAGIC_V2) {
        return 1;
    }
    return ((v & OMB_BOOTFLAG_MAGIC_V1_MASK) == OMB_BOOTFLAG_MAGIC_V1) &&
           ((v & OMB_BOOTFLAG_ONCE_MASK) != OMB_BOOTFLAG_ONCE_MASK);
}

/* Decode an owned v1/v2 byte into v2 fields. Returns 0 on success, -1 if foreign. */
static inline int omb_bootflag_decode(unsigned v, unsigned *once_f, unsigned *def_f)
{
    if (!omb_bootflag_ours(v) || (once_f == 0) || (def_f == 0)) {
        return -1;
    }
    if (v == 0u) {
        *once_f = OMB_ONCE_NONE;
        *def_f  = OMB_DEF_MACOS;
        return 0;
    }
    *once_f = (v >> OMB_BOOTFLAG_ONCE_SHIFT) & OMB_BOOTFLAG_ONCE_MASK;
    if ((v & OMB_BOOTFLAG_MAGIC_V2_MASK) == OMB_BOOTFLAG_MAGIC_V2) {
        *def_f = (v >> OMB_BOOTFLAG_DEF_SHIFT) & 0x03u;
    } else {
        *def_f = (v & OMB_BOOTFLAG_V1_DEFAULT_ANDROID) ? OMB_DEF_ANDROID : OMB_DEF_MACOS;
    }
    return 0;
}

/* Canonical v2 byte encoding: 0x00 when (NONE, MACOS), else 0xE0 | once | (def << 2). */
static inline unsigned omb_bootflag_encode(unsigned once_f, unsigned def_f)
{
    unsigned o = once_f & 0x03u;
    unsigned d = def_f & 0x03u;

    if ((o == OMB_ONCE_NONE) && (d == OMB_DEF_MACOS)) {
        return 0x00u;
    }
    return OMB_BOOTFLAG_MAGIC_V2 | (o << OMB_BOOTFLAG_ONCE_SHIFT) | (d << OMB_BOOTFLAG_DEF_SHIFT);
}

/*
 * Apply a writer request to `old`. Returns 0 and writes `*out` on success;
 * returns -1 when `old` is foreign, `req` is unknown, or `req` is a reserved
 * Windows request (9/10).
 */
static inline int omb_bootflag_apply(unsigned old, int req, unsigned *out)
{
    unsigned once_f = 0u;
    unsigned def_f  = 0u;

    if ((out == 0) || (omb_bootflag_decode(old, &once_f, &def_f) != 0)) {
        return -1;
    }
    switch (req) {
    case OMB_REQ_ONCE_ANDROID:    once_f = OMB_ONCE_ANDROID; break;
    case OMB_REQ_ONCE_MACOS:      once_f = OMB_ONCE_MACOS;   break;
    case OMB_REQ_ONCE_UBUNTU:     once_f = OMB_ONCE_UBUNTU;  break;
    case OMB_REQ_ONCE_CLEAR:      once_f = OMB_ONCE_NONE;    break;
    case OMB_REQ_DEFAULT_ANDROID: def_f  = OMB_DEF_ANDROID;  break;
    case OMB_REQ_DEFAULT_MACOS:   def_f  = OMB_DEF_MACOS;    break;
    case OMB_REQ_DEFAULT_UBUNTU:  def_f  = OMB_DEF_UBUNTU;   break;
    case OMB_REQ_RESET:           once_f = OMB_ONCE_NONE; def_f = OMB_DEF_MACOS; break;
    default:
        return -1;
    }
    *out = omb_bootflag_encode(once_f, def_f);
    return 0;
}

/* Pre-OS selector 5-step decision order (Spec 02 §3.3). */
static inline struct omb_sel_out omb_select(const struct omb_sel_in *in)
{
    struct omb_sel_out o;
    unsigned once_f = 0u;
    unsigned def_f  = 0u;
    int had_once    = 0;

    o.target         = OMB_TARGET_MACOS;
    o.write_flag     = 0;
    o.new_flag       = 0u;
    o.if_write_fails = OMB_TARGET_MACOS;

    if ((in == 0) || !in->can_run || in->bootmode_stock || !in->have_uefi) {
        o.target = OMB_TARGET_STOCK;
        return o;
    }
    if (in->key_down) {
        o.target = OMB_TARGET_FASTBOOT;
        return o;
    }
    if (!in->flag_ok || (omb_bootflag_decode(in->flag, &once_f, &def_f) != 0)) {
        o.target = in->key_up ? OMB_TARGET_ANDROID : OMB_TARGET_MACOS;
        return o;
    }

    had_once = (once_f != OMB_ONCE_NONE);
    if (in->key_up) {
        unsigned eff;
        if (had_once) {
            eff = once_f;
        } else if (def_f == OMB_DEF_ANDROID) {
            eff = OMB_ONCE_ANDROID;
        } else if (def_f == OMB_DEF_UBUNTU) {
            eff = OMB_ONCE_UBUNTU;
        } else {
            eff = OMB_ONCE_MACOS;
        }
        o.target = (eff == OMB_ONCE_MACOS) ? OMB_TARGET_ANDROID : OMB_TARGET_MACOS;
    } else if (!had_once) {
        switch (def_f) {
        case OMB_DEF_ANDROID: o.target = OMB_TARGET_ANDROID; break;
        case OMB_DEF_UBUNTU:  o.target = OMB_TARGET_UBUNTU;  break;
        default:              o.target = OMB_TARGET_MACOS;   break;
        }
    } else {
        if (once_f == OMB_ONCE_ANDROID) {
            o.target = OMB_TARGET_ANDROID;
        } else if (once_f == OMB_ONCE_UBUNTU) {
            o.target = OMB_TARGET_UBUNTU;
        } else {
            o.target = OMB_TARGET_MACOS;
        }
    }

    if (had_once) {
        o.write_flag = 1;
        o.new_flag   = omb_bootflag_encode(OMB_ONCE_NONE, def_f);
    }
    return o;
}

#ifdef __cplusplus
}
#endif

#endif /* OPENMULTIBOOT_BOOTFLAG_H */
