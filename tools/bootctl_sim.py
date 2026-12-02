#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenMultiBoot Spec 02 Reference Implementation & State Machine Simulator.

Implements:
  1. PMIC SDAM v2 Boot Flag ABI (bit-exact with C99 bootflag.h):
     - Ownership check (0x00 baseline, frozen 0xA0 v1 input family, active 0xE0 v2 family)
     - Atomic ONCE consumption & persistent DEFAULT preservation
     - Foreign-byte & reserved Windows request (9/10) refusal
     - Pre-OS selector 5-step decision function + 48-byte Decision Record handoff
  2. Generic 64-byte Control Block (`OMBCv1`) for UEFI NVRAM / pstore / ESP file backends:
     - Little-endian packing, generation counter, IEEE CRC-32 integrity validation
  3. Pre-OS Anti-Bootloop & Battery-Safe Health Guard FSM (bit-exact with bootguard_sdam.h):
     - 0x00 -> 0x51 (primary) -> 0x56 (rollback) -> 0x58 (halt: fastboot if USB & >=3600mV else shutdown)
     - Healthy disarm (0x51/0x56 -> 0x00) and foreign-byte read-only bypass
     - Multi-boot sequence simulator CLI
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import zlib
from dataclasses import asdict, dataclass
from enum import IntEnum
from typing import Any

# ---------------------------------------------------------------------------
# Spec 02 Profile A: PMIC SDAM v2 Boot Flag Constants
# ---------------------------------------------------------------------------

SDAM_FLAG_PPID = 0x071
SDAM_FLAG_OFFSET = 0x49
SDAM_FLAG_MAGIC_V1 = 0xA0
SDAM_FLAG_MAGIC_V1_MASK = 0xF8
SDAM_FLAG_DEFAULT_ANDROID_V1 = 0x04
SDAM_FLAG_ONCE_MASK = 0x03
SDAM_FLAG_MAGIC_V2 = 0xE0
SDAM_FLAG_MAGIC_V2_MASK = 0xF0
SDAM_FLAG_ONCE_SHIFT = 0
SDAM_FLAG_DEF_SHIFT = 2


class OnceField(IntEnum):
    NONE = 0
    ANDROID = 1
    MACOS = 2
    UBUNTU = 3


class DefaultField(IntEnum):
    MACOS = 0
    ANDROID = 1
    UBUNTU = 2
    WINDOWS_RESERVED = 3


class SelectorTarget(IntEnum):
    STOCK = 0
    ANDROID = 1
    MACOS = 2
    FASTBOOT = 3
    UBUNTU = 4


class BootFlagRequest(IntEnum):
    ONCE_ANDROID = 1
    ONCE_MACOS = 2
    ONCE_CLEAR = 3
    DEFAULT_ANDROID = 4
    DEFAULT_MACOS = 5
    RESET = 6
    ONCE_UBUNTU = 7
    DEFAULT_UBUNTU = 8
    ONCE_WINDOWS = 9
    DEFAULT_WINDOWS = 10


REQUEST_BY_NAME: dict[str, BootFlagRequest] = {
    "once-android": BootFlagRequest.ONCE_ANDROID,
    "once-macos": BootFlagRequest.ONCE_MACOS,
    "once-clear": BootFlagRequest.ONCE_CLEAR,
    "default-android": BootFlagRequest.DEFAULT_ANDROID,
    "default-macos": BootFlagRequest.DEFAULT_MACOS,
    "reset": BootFlagRequest.RESET,
    "once-ubuntu": BootFlagRequest.ONCE_UBUNTU,
    "default-ubuntu": BootFlagRequest.DEFAULT_UBUNTU,
    "once-windows": BootFlagRequest.ONCE_WINDOWS,
    "default-windows": BootFlagRequest.DEFAULT_WINDOWS,
}


class ControlRefusedError(ValueError):
    """Raised when a control operation MUST be refused (CLI exit code 3)."""


class ControlCorruptError(ValueError):
    """Raised when a generic 64B control block has bad magic/version/CRC."""


def sdam_flag_ours(val: int) -> bool:
    """True iff byte is 0x00 baseline, active v2 (0xE0..0xEF), or valid frozen v1 (0xA0..0xA6 excl 0xA3/0xA7)."""
    if not isinstance(val, int) or isinstance(val, bool) or val < 0 or val > 0xFF:
        return False
    if val == 0x00:
        return True
    if (val & SDAM_FLAG_MAGIC_V2_MASK) == SDAM_FLAG_MAGIC_V2:
        return True
    return (
        (val & SDAM_FLAG_MAGIC_V1_MASK) == SDAM_FLAG_MAGIC_V1
        and (val & SDAM_FLAG_ONCE_MASK) != SDAM_FLAG_ONCE_MASK
    )


def sdam_flag_decode(val: int) -> tuple[OnceField, DefaultField]:
    """Decode an owned SDAM v1/v2 byte into (OnceField, DefaultField); raises ControlRefusedError if foreign."""
    if not sdam_flag_ours(val):
        raise ControlRefusedError(f"foreign boot flag byte 0x{val:02x}")
    if val == 0x00:
        return OnceField.NONE, DefaultField.MACOS
    once_f = OnceField((val >> SDAM_FLAG_ONCE_SHIFT) & SDAM_FLAG_ONCE_MASK)
    if (val & SDAM_FLAG_MAGIC_V2_MASK) == SDAM_FLAG_MAGIC_V2:
        def_f = DefaultField((val >> SDAM_FLAG_DEF_SHIFT) & 0x03)
    else:
        def_f = (
            DefaultField.ANDROID
            if (val & SDAM_FLAG_DEFAULT_ANDROID_V1)
            else DefaultField.MACOS
        )
    return once_f, def_f


def sdam_flag_encode(once_f: OnceField | int, def_f: DefaultField | int) -> int:
    """Canonical v2 encoding: 0x00 when (NONE, MACOS), else 0xE0 | once | (default << 2)."""
    o = int(once_f) & 0x03
    d = int(def_f) & 0x03
    if o == OnceField.NONE and d == DefaultField.MACOS:
        return 0x00
    return SDAM_FLAG_MAGIC_V2 | (o << SDAM_FLAG_ONCE_SHIFT) | (d << SDAM_FLAG_DEF_SHIFT)


def sdam_flag_apply(old: int, req: BootFlagRequest | int | str) -> int:
    """Apply a writer request to `old`. Refuses foreign bytes and reserved Windows requests (9/10)."""
    once_f, def_f = sdam_flag_decode(old)

    if isinstance(req, str):
        if req not in REQUEST_BY_NAME:
            raise ControlRefusedError(f"unknown boot flag request: {req!r}")
        req_enum = REQUEST_BY_NAME[req]
    else:
        try:
            req_enum = BootFlagRequest(int(req))
        except ValueError as exc:
            raise ControlRefusedError(f"unknown boot flag request id: {req!r}") from exc

    if req_enum in (BootFlagRequest.ONCE_WINDOWS, BootFlagRequest.DEFAULT_WINDOWS):
        raise ControlRefusedError(f"request {req_enum.name} is reserved and refused by Spec 02")

    if req_enum == BootFlagRequest.ONCE_ANDROID:
        once_f = OnceField.ANDROID
    elif req_enum == BootFlagRequest.ONCE_MACOS:
        once_f = OnceField.MACOS
    elif req_enum == BootFlagRequest.ONCE_UBUNTU:
        once_f = OnceField.UBUNTU
    elif req_enum == BootFlagRequest.ONCE_CLEAR:
        once_f = OnceField.NONE
    elif req_enum == BootFlagRequest.DEFAULT_ANDROID:
        def_f = DefaultField.ANDROID
    elif req_enum == BootFlagRequest.DEFAULT_MACOS:
        def_f = DefaultField.MACOS
    elif req_enum == BootFlagRequest.DEFAULT_UBUNTU:
        def_f = DefaultField.UBUNTU
    elif req_enum == BootFlagRequest.RESET:
        once_f = OnceField.NONE
        def_f = DefaultField.MACOS

    return sdam_flag_encode(once_f, def_f)


@dataclass(frozen=True)
class SelectorInput:
    can_run: bool = True
    bootmode_stock: bool = False
    have_uefi: bool = True
    key_down: bool = False
    key_up: bool = False
    flag_ok: bool = True
    flag: int = 0x00


@dataclass(frozen=True)
class SelectorDecision:
    target: SelectorTarget
    write_flag: bool
    new_flag: int
    if_write_fails: SelectorTarget = SelectorTarget.MACOS


def sdam_select(sel_in: SelectorInput) -> SelectorDecision:
    """Bit-exact reference implementation of Pre-OS selector decision logic (Spec 02 §3.3)."""
    if not sel_in.can_run or sel_in.bootmode_stock or not sel_in.have_uefi:
        return SelectorDecision(target=SelectorTarget.STOCK, write_flag=False, new_flag=0)

    if sel_in.key_down:
        return SelectorDecision(target=SelectorTarget.FASTBOOT, write_flag=False, new_flag=0)

    if not sel_in.flag_ok or not sdam_flag_ours(sel_in.flag):
        target = SelectorTarget.ANDROID if sel_in.key_up else SelectorTarget.MACOS
        return SelectorDecision(target=target, write_flag=False, new_flag=0)

    once_f, def_f = sdam_flag_decode(sel_in.flag)
    had_once = once_f != OnceField.NONE

    if sel_in.key_up:
        if had_once:
            eff = once_f
        elif def_f == DefaultField.ANDROID:
            eff = OnceField.ANDROID
        elif def_f == DefaultField.UBUNTU:
            eff = OnceField.UBUNTU
        else:
            eff = OnceField.MACOS

        if eff == OnceField.ANDROID:
            target = SelectorTarget.MACOS
        elif eff == OnceField.MACOS:
            target = SelectorTarget.ANDROID
        else:
            target = SelectorTarget.MACOS
    elif not had_once:
        if def_f == DefaultField.ANDROID:
            target = SelectorTarget.ANDROID
        elif def_f == DefaultField.UBUNTU:
            target = SelectorTarget.UBUNTU
        else:
            # DefaultField.MACOS and DefaultField.WINDOWS_RESERVED both fail-safe to MACOS.
            target = SelectorTarget.MACOS
    else:
        if once_f == OnceField.ANDROID:
            target = SelectorTarget.ANDROID
        elif once_f == OnceField.UBUNTU:
            target = SelectorTarget.UBUNTU
        else:
            target = SelectorTarget.MACOS

    if had_once:
        return SelectorDecision(
            target=target,
            write_flag=True,
            new_flag=sdam_flag_encode(OnceField.NONE, def_f),
            if_write_fails=SelectorTarget.MACOS,
        )
    return SelectorDecision(target=target, write_flag=False, new_flag=0)


# ---------------------------------------------------------------------------
# Pre-OS -> UEFI 48-byte Decision Record Handoff
# ---------------------------------------------------------------------------

DECISION_RECORD_MAGIC = 0x4C45535753504950  # "PIPSWSEL" LE
DECISION_RECORD_VERSION = 1
DECISION_RECORD_FMT = "<6Q"


@dataclass(frozen=True)
class DecisionRecord:
    flag_read_ok: bool
    flag_read: int
    target: SelectorTarget
    key_up: bool
    key_down: bool
    wrote_flag: bool
    flag_now: int

    def pack(self) -> bytes:
        flag_read_slot = ((1 if self.flag_read_ok else 0) << 8) | (self.flag_read & 0xFF)
        keys_slot = (1 if self.key_up else 0) | ((1 if self.key_down else 0) << 1)
        flag_now_slot = ((1 if self.wrote_flag else 0) << 32) | (self.flag_now & 0xFF)
        return struct.pack(
            DECISION_RECORD_FMT,
            DECISION_RECORD_MAGIC,
            DECISION_RECORD_VERSION,
            flag_read_slot,
            int(self.target),
            keys_slot,
            flag_now_slot,
        )

    @classmethod
    def resolve_preferred(
        cls,
        raw: bytes,
        live_flag: int,
        config_default: str,
        record_valid: bool = True,
    ) -> str:
        """Resolve UEFI picker preferred OS from decision record; returns config_default if stale/invalid."""
        if not record_valid or len(raw) < struct.calcsize(DECISION_RECORD_FMT):
            return config_default
        magic, version, _fread, target_val, _keys, fnow = struct.unpack_from(DECISION_RECORD_FMT, raw, 0)
        if magic != DECISION_RECORD_MAGIC or version != DECISION_RECORD_VERSION:
            return config_default
        if (fnow & 0xFF) != (live_flag & 0xFF):
            return config_default
        if target_val == int(SelectorTarget.MACOS):
            return "macos"
        if target_val == int(SelectorTarget.UBUNTU):
            return "ubuntu"
        return config_default


# ---------------------------------------------------------------------------
# Spec 02 Profile B: Generic 64-byte Cross-Platform Control Block (`OMBCv1`)
# ---------------------------------------------------------------------------

GCB_MAGIC = b"OMBCv1\x00\x00"
GCB_VERSION = 1
GCB_FLAG_USING_ROLLBACK = 0x0001
GCB_FLAG_LAST_FAILED = 0x0002
GCB_FMT = "<8sHHIBBH16s16sQI"
GCB_SIZE = 64
assert struct.calcsize(GCB_FMT) == GCB_SIZE


@dataclass
class GenericControlBlock:
    version: int = GCB_VERSION
    flags: int = 0
    generation: int = 0
    guard_fail_count: int = 0
    guard_max_fails: int = 2
    once_id: str = ""
    default_id: str = ""
    last_error_code: int = 0

    def pack(self) -> bytes:
        once_b = self.once_id.encode("utf-8")
        def_b = self.default_id.encode("utf-8")
        if len(once_b) > 16 or len(def_b) > 16:
            raise ValueError("entry id exceeds 16-byte GenericControlBlock slot")
        body = struct.pack(
            "<8sHHIBBH16s16sQ",
            GCB_MAGIC,
            self.version,
            self.flags & 0xFFFF,
            self.generation & 0xFFFFFFFF,
            self.guard_fail_count & 0xFF,
            self.guard_max_fails & 0xFF,
            0,
            once_b.ljust(16, b"\x00"),
            def_b.ljust(16, b"\x00"),
            self.last_error_code & 0xFFFFFFFFFFFFFFFF,
        )
        crc = zlib.crc32(body) & 0xFFFFFFFF
        return body + struct.pack("<I", crc)

    @classmethod
    def unpack(cls, raw: bytes) -> "GenericControlBlock":
        if len(raw) != GCB_SIZE:
            raise ControlCorruptError(f"expected {GCB_SIZE} bytes, got {len(raw)}")
        if raw == b"\x00" * GCB_SIZE:
            return cls()
        (
            magic,
            version,
            flags,
            generation,
            fail_count,
            max_fails,
            _reserved,
            once_b,
            def_b,
            last_err,
            stored_crc,
        ) = struct.unpack(GCB_FMT, raw)
        if magic != GCB_MAGIC:
            raise ControlCorruptError(f"invalid magic: {magic!r}")
        if version != GCB_VERSION:
            raise ControlCorruptError(f"unsupported version: {version}")
        calc_crc = zlib.crc32(raw[:60]) & 0xFFFFFFFF
        if stored_crc != calc_crc:
            raise ControlCorruptError(
                f"CRC32 mismatch: stored 0x{stored_crc:08x} != computed 0x{calc_crc:08x}"
            )
        return cls(
            version=version,
            flags=flags,
            generation=generation,
            guard_fail_count=fail_count,
            guard_max_fails=max_fails,
            once_id=once_b.split(b"\x00", 1)[0].decode("utf-8"),
            default_id=def_b.split(b"\x00", 1)[0].decode("utf-8"),
            last_error_code=last_err,
        )

    def consume_once(self) -> tuple[str | None, bool]:
        """Atomically consume once_id; returns (effective_target_or_none, mutated)."""
        if self.once_id:
            target = self.once_id
            self.once_id = ""
            self.generation += 1
            return target, True
        return (self.default_id or None), False


# ---------------------------------------------------------------------------
# Spec 02 §5: Pre-OS Anti-Bootloop & Battery-Safe Health Guard FSM
# ---------------------------------------------------------------------------

SDAM_GUARD_OFFSET = 0x4A
SDAM_GUARD_MAGIC = 0x50
SDAM_GUARD_MAGIC_MASK = 0xF0
SDAM_GUARD_COUNT_MASK = 0x03
SDAM_GUARD_FLAG_ROLLBACK = 0x04
SDAM_GUARD_FLAG_LAST_FAIL = 0x08
SDAM_GUARD_FLAGS_MASK = 0x0C
SDAM_GUARD_LOW_BATT_MV = 3600


class GuardAction(IntEnum):
    NORMAL = 0
    ROLLBACK = 1
    HALT_FASTBOOT = 2
    HALT_SHUTDOWN = 3
    FOREIGN_BYPASS = 4


@dataclass(frozen=True)
class GuardDecision:
    action: GuardAction
    write_byte: bool
    next_byte: int
    prev_count: int


def sdam_guard_ours(val: int) -> bool:
    if not isinstance(val, int) or isinstance(val, bool) or val < 0 or val > 0xFF:
        return False
    if val == 0x00:
        return True
    return (val & SDAM_GUARD_MAGIC_MASK) == SDAM_GUARD_MAGIC


def sdam_guard_count(val: int) -> int:
    if not sdam_guard_ours(val):
        return 0
    return val & SDAM_GUARD_COUNT_MASK


def sdam_guard_flags(val: int) -> int:
    if not sdam_guard_ours(val):
        return 0
    return val & SDAM_GUARD_FLAGS_MASK


def sdam_guard_encode(count: int, flags: int) -> int:
    c = count & SDAM_GUARD_COUNT_MASK
    f = flags & SDAM_GUARD_FLAGS_MASK
    return (SDAM_GUARD_MAGIC | c | f) if (c or f) else 0x00


def sdam_guard_clear(old: int) -> int:
    """Healthy-boot disarm: returns 0x00 iff `old` is owned; refuses foreign bytes."""
    if not sdam_guard_ours(old):
        raise ControlRefusedError(f"foreign guard byte 0x{old:02x}: disarm refused")
    return 0x00


def sdam_guard_next_action(
    val: int,
    has_rollback: bool,
    usb_present: bool,
    battery_low_mv: int = 0,
    low_batt_threshold_mv: int = SDAM_GUARD_LOW_BATT_MV,
) -> GuardDecision:
    """Bit-exact reference implementation of piano_bootguard_next_action (Spec 02 §5)."""
    if not sdam_guard_ours(val):
        return GuardDecision(
            action=GuardAction.FOREIGN_BYPASS,
            write_byte=False,
            next_byte=val,
            prev_count=0,
        )

    count = sdam_guard_count(val)
    if count == 0:
        return GuardDecision(
            action=GuardAction.NORMAL,
            write_byte=True,
            next_byte=sdam_guard_encode(1, 0),  # 0x51
            prev_count=0,
        )

    if count == 1 and has_rollback:
        return GuardDecision(
            action=GuardAction.ROLLBACK,
            write_byte=True,
            next_byte=sdam_guard_encode(2, SDAM_GUARD_FLAG_ROLLBACK),  # 0x56
            prev_count=1,
        )

    batt_low = 0 < battery_low_mv < low_batt_threshold_mv
    action = GuardAction.HALT_FASTBOOT if (usb_present and not batt_low) else GuardAction.HALT_SHUTDOWN
    return GuardDecision(
        action=action,
        write_byte=True,
        next_byte=sdam_guard_encode(0, SDAM_GUARD_FLAG_LAST_FAIL),  # 0x58
        prev_count=count,
    )


def simulate_guard_sequence(
    outcomes: list[str],
    initial_byte: int = 0x00,
    has_rollback: bool = True,
    usb_present: bool = False,
    battery_mv: int = 0,
) -> list[dict[str, Any]]:
    """
    Simulate consecutive boot attempts under the Spec 02 Pre-OS + In-OS Health Guard.
    Each item in `outcomes` is 'fail' (crashes before health milestone) or 'healthy' (confirms health).
    """
    cell = initial_byte
    trace: list[dict[str, Any]] = []

    for idx, outcome in enumerate(outcomes, start=1):
        before = cell
        dec = sdam_guard_next_action(
            cell,
            has_rollback=has_rollback,
            usb_present=usb_present,
            battery_low_mv=battery_mv,
        )
        if dec.write_byte:
            cell = dec.next_byte

        step_info: dict[str, Any] = {
            "attempt": idx,
            "byte_before": f"0x{before:02x}",
            "action": dec.action.name,
            "byte_after_preos": f"0x{cell:02x}",
            "outcome": outcome,
        }

        if dec.action in (GuardAction.HALT_FASTBOOT, GuardAction.HALT_SHUTDOWN):
            step_info["byte_final"] = f"0x{cell:02x}"
            step_info["halted"] = True
            trace.append(step_info)
            break

        if outcome == "healthy" and sdam_guard_ours(cell):
            cell = sdam_guard_clear(cell)
        step_info["byte_final"] = f"0x{cell:02x}"
        step_info["halted"] = False
        trace.append(step_info)

    return trace


# ---------------------------------------------------------------------------
# CLI Entry Point
# ---------------------------------------------------------------------------

def _parse_int(text: str) -> int:
    return int(text, 0)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="OpenMultiBoot Spec 02 Boot Control & Anti-Bootloop Health Guard Reference Simulator."
    )
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_apply = sub.add_parser("flag-apply", help="Apply a Spec 02 SDAM v2 boot-flag request")
    p_apply.add_argument("--old", type=_parse_int, default=0, help="Existing SDAM byte (e.g. 0x00)")
    p_apply.add_argument("--req", required=True, help="Request name or ID (1..10)")
    p_apply.add_argument("--json", action="store_true")

    p_sel = sub.add_parser("flag-select", help="Run Pre-OS selector decision on SDAM byte")
    p_sel.add_argument("--flag", type=_parse_int, default=0)
    p_sel.add_argument("--vol-up", action="store_true")
    p_sel.add_argument("--vol-down", action="store_true")
    p_sel.add_argument("--bootmode-stock", action="store_true")
    p_sel.add_argument("--json", action="store_true")

    p_sim = sub.add_parser("guard-sim", help="Simulate Anti-Bootloop Health Guard boot sequence")
    p_sim.add_argument(
        "--sequence",
        default="fail,fail,fail",
        help="Comma-separated outcomes: fail,healthy",
    )
    p_sim.add_argument("--initial", type=_parse_int, default=0)
    p_sim.add_argument("--has-rollback", action="store_true")
    p_sim.add_argument("--usb", action="store_true")
    p_sim.add_argument("--battery-mv", type=int, default=0)
    p_sim.add_argument("--json", action="store_true")

    args = parser.parse_args(argv)

    if args.cmd == "flag-apply":
        req_val: str | int = int(args.req) if args.req.isdigit() else args.req
        try:
            new_byte = sdam_flag_apply(args.old, req_val)
            once_f, def_f = sdam_flag_decode(new_byte)
        except ControlRefusedError as exc:
            if args.json:
                print(json.dumps({"schema_version": 1, "ok": False, "error": str(exc)}, indent=2))
            else:
                print(f"REFUSED: {exc}", file=sys.stderr)
            return 3
        payload = {
            "schema_version": 1,
            "ok": True,
            "old_hex": f"0x{args.old:02x}",
            "new_hex": f"0x{new_byte:02x}",
            "once": once_f.name.lower(),
            "default": def_f.name.lower(),
        }
        if args.json:
            print(json.dumps(payload, indent=2))
        else:
            print(
                f"flag 0x{args.old:02x} -> 0x{new_byte:02x} "
                f"(default={def_f.name.lower()}, once={once_f.name.lower()})"
            )
        return 0

    if args.cmd == "flag-select":
        dec = sdam_select(
            SelectorInput(
                flag=args.flag,
                key_up=args.vol_up,
                key_down=args.vol_down,
                bootmode_stock=args.bootmode_stock,
            )
        )
        out = {
            "schema_version": 1,
            "target": dec.target.name.lower(),
            "write_flag": dec.write_flag,
            "new_flag_hex": f"0x{dec.new_flag:02x}",
            "if_write_fails": dec.if_write_fails.name.lower(),
        }
        if args.json:
            print(json.dumps(out, indent=2))
        else:
            print(
                f"target={out['target']} write_flag={out['write_flag']} "
                f"new_flag={out['new_flag_hex']}"
            )
        return 0

    if args.cmd == "guard-sim":
        outcomes = [s.strip() for s in args.sequence.split(",") if s.strip()]
        trace = simulate_guard_sequence(
            outcomes=outcomes,
            initial_byte=args.initial,
            has_rollback=args.has_rollback,
            usb_present=args.usb,
            battery_mv=args.battery_mv,
        )
        if args.json:
            print(json.dumps({"schema_version": 1, "trace": trace}, indent=2))
        else:
            for step in trace:
                print(
                    f"Attempt {step['attempt']}: {step['byte_before']} -> {step['action']} "
                    f"(pre-OS {step['byte_after_preos']}, outcome={step['outcome']}, final={step['byte_final']})"
                )
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
