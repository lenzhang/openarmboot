#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenMultiBoot v1.0 Automated Conformance Test Suite.

Covers:
  - Suite A: Spec 01 Manifest Schema & Semantic Invariants (`tools/multiboot_validate.py`)
  - Suite B: Spec 02 SDAM v2 Boot Flag Bit-Exact Codec, Atomicity, & Selector Matrix
  - Suite C: Spec 02 Generic 64-byte Control Block (`OMBCv1`) & Corruption Refusal
  - Suite D: Spec 02 Anti-Bootloop & Battery-Safe Health Guard FSM
  - Suite E: CLI End-to-End Integration & Standard Exit Codes
"""

from __future__ import annotations

import json
import subprocess
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bootctl_sim import (  # noqa: E402
    BootFlagRequest,
    ControlCorruptError,
    ControlRefusedError,
    DecisionRecord,
    DefaultField,
    GCB_FLAG_LAST_FAILED,
    GCB_FLAG_USING_ROLLBACK,
    GenericControlBlock,
    GuardAction,
    OnceField,
    SDAM_GUARD_FLAG_LAST_FAIL,
    SDAM_GUARD_FLAG_ROLLBACK,
    SelectorInput,
    SelectorTarget,
    sdam_flag_apply,
    sdam_flag_decode,
    sdam_flag_encode,
    sdam_flag_ours,
    sdam_guard_clear,
    sdam_guard_count,
    sdam_guard_encode,
    sdam_guard_flags,
    sdam_guard_next_action,
    sdam_guard_ours,
    sdam_select,
    simulate_guard_sequence,
)
from tools.multiboot_validate import (  # noqa: E402
    MAX_MANIFEST_BYTES,
    validate_manifest_bytes,
    validate_manifest_file,
)


# ===========================================================================
# Suite A: Spec 01 Manifest Validation & Semantic Invariants
# ===========================================================================


class TestManifestConformance(unittest.TestCase):
    def test_reference_tablet_manifest_valid_level3(self) -> None:
        res = validate_manifest_file(REPO_ROOT / "examples" / "multiboot-arm64-tablet.toml")
        self.assertTrue(res.valid, f"unexpected errors: {res.errors}")
        self.assertEqual(res.default_entry, "macos")
        self.assertEqual(res.backend, "sdam-v2")
        self.assertTrue(any("Level 3" in h for h in res.conformance_hints))

    def test_minimal_manifest_valid_level1(self) -> None:
        res = validate_manifest_file(REPO_ROOT / "examples" / "multiboot-minimal.toml")
        self.assertTrue(res.valid, f"unexpected errors: {res.errors}")
        self.assertEqual(res.default_entry, "linux")
        self.assertEqual(res.backend, "uefi-nvram")
        self.assertTrue(any("Level 1" in h for h in res.conformance_hints))

    def test_reject_duplicate_entry_ids(self) -> None:
        toml = b"""
version = 1
[boot]
default = "os1"
timeout = 5
[[entry]]
id = "os1"
title = "OS One"
type = "linux"
path = "Payloads/vmlinuz"
[[entry]]
id = "os1"
title = "OS Duplicate"
type = "linux"
path = "Payloads/vmlinuz2"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("duplicate entry id" in e for e in res.errors))

    def test_reject_missing_default_target(self) -> None:
        toml = b"""
version = 1
[boot]
default = "nonexistent"
timeout = 5
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/vmlinuz"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("boot.default" in e for e in res.errors))

    def test_reject_path_traversal(self) -> None:
        toml = b"""
version = 1
[boot]
default = "linux"
timeout = 0
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/../../secret.bin"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("traversal" in e for e in res.errors))

    def test_reject_invalid_guard_timeout_under_60s(self) -> None:
        toml = b"""
version = 1
[boot]
default = "linux"
timeout = 0
guard_timeout_sec = 30
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/vmlinuz"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("guard_timeout_sec" in e for e in res.errors))

    def test_reject_windows_forced_guard(self) -> None:
        toml = b"""
version = 1
[boot]
default = "win"
timeout = 3
[[entry]]
id = "win"
title = "Windows"
type = "windows"
persistent = true
guard = "always"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("WinRE" in e for e in res.errors))

    def test_reject_sdam_colliding_offsets(self) -> None:
        toml = b"""
version = 1
[boot]
default = "linux"
timeout = 0
[control]
backend = "sdam-v2"
sdam_ppid = 113
flag_offset = 73
guard_offset = 73
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/vmlinuz"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("flag_offset and guard_offset" in e for e in res.errors))

    def test_reject_invalid_rollback_reference(self) -> None:
        toml = b"""
version = 1
[boot]
default = "macos"
timeout = 5
[[entry]]
id = "macos"
title = "macOS"
type = "xnu"
path = "Payloads/kernel.macho"
persistent = true
rollback_id = "linux"
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/vmlinuz"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("role='rollback'" in e for e in res.errors))
        self.assertTrue(any("type 'linux' != 'xnu'" in e for e in res.errors))

    def test_reject_oversized_manifest_over_64kib(self) -> None:
        oversized = b"# " + (b"A" * MAX_MANIFEST_BYTES)
        res = validate_manifest_bytes(oversized)
        self.assertFalse(res.valid)
        self.assertTrue(any("64 KiB" in e for e in res.errors))

    def test_reject_unknown_schema_property(self) -> None:
        toml = b"""
version = 1
unknown_top = true
[boot]
default = "linux"
timeout = 0
[[entry]]
id = "linux"
title = "Linux"
type = "linux"
path = "Payloads/vmlinuz"
"""
        res = validate_manifest_bytes(toml)
        self.assertFalse(res.valid)
        self.assertTrue(any("unknown property 'unknown_top'" in e for e in res.errors))


# ===========================================================================
# Suite B: Spec 02 SDAM v2 Boot Flag Bit-Exact Compatibility & Selector
# ===========================================================================


class TestSdamBootFlagV2(unittest.TestCase):
    def test_exhaustive_256_byte_ownership_classification(self) -> None:
        expected_v1 = {0xA0, 0xA1, 0xA2, 0xA4, 0xA5, 0xA6}
        expected_v2 = set(range(0xE0, 0xF0))
        expected_ours = {0x00} | expected_v1 | expected_v2

        for b in range(256):
            if b in expected_ours:
                self.assertTrue(sdam_flag_ours(b), f"0x{b:02x} must be ours")
                once_f, def_f = sdam_flag_decode(b)
                self.assertIn(once_f, OnceField)
                self.assertIn(def_f, DefaultField)
            else:
                self.assertFalse(sdam_flag_ours(b), f"0x{b:02x} must be foreign")
                with self.assertRaises(ControlRefusedError):
                    sdam_flag_decode(b)

        # Explicitly verify v1 dual-ONCE conflict bytes 0xA3 / 0xA7 stay foreign.
        self.assertFalse(sdam_flag_ours(0xA3))
        self.assertFalse(sdam_flag_ours(0xA7))

    def test_canonical_v2_encoding_and_v1_upgrade(self) -> None:
        # Baseline canonicalizes (NONE, MACOS) to 0x00, never 0xE0.
        self.assertEqual(sdam_flag_encode(OnceField.NONE, DefaultField.MACOS), 0x00)
        self.assertEqual(sdam_flag_apply(0x00, "once-android"), 0xE1)
        self.assertEqual(sdam_flag_apply(0x00, "once-macos"), 0xE2)
        self.assertEqual(sdam_flag_apply(0x00, "once-ubuntu"), 0xE3)
        self.assertEqual(sdam_flag_apply(0x00, "default-android"), 0xE4)
        self.assertEqual(sdam_flag_apply(0x00, "default-ubuntu"), 0xE8)
        self.assertEqual(sdam_flag_apply(0xE8, "once-android"), 0xE9)
        self.assertEqual(sdam_flag_apply(0xE9, "once-clear"), 0xE8)
        self.assertEqual(sdam_flag_apply(0xE9, "reset"), 0x00)

        # Legacy v1 input (0xA4 = default-android, no once) upgrades cleanly to v2 on write.
        self.assertEqual(sdam_flag_decode(0xA4), (OnceField.NONE, DefaultField.ANDROID))
        self.assertEqual(sdam_flag_apply(0xA4, "once-ubuntu"), 0xE7)
        self.assertEqual(sdam_flag_apply(0xA4, "default-macos"), 0x00)

    def test_windows_reserved_and_foreign_bytes_refused(self) -> None:
        for bad_req in (
            BootFlagRequest.ONCE_WINDOWS,
            BootFlagRequest.DEFAULT_WINDOWS,
            "once-windows",
            "default-windows",
            9,
            10,
            99,
        ):
            with self.assertRaises(ControlRefusedError):
                sdam_flag_apply(0x00, bad_req)

        for foreign in (0x01, 0x55, 0xA3, 0xA7, 0xB1, 0xFF):
            with self.assertRaises(ControlRefusedError):
                sdam_flag_apply(foreign, "once-android")

    def test_selector_atomic_oneshot_consume_and_default_preserve(self) -> None:
        # 0xE9 = default Ubuntu (2 << 2 = 8) + once Android (1) | 0xE0.
        dec = sdam_select(SelectorInput(flag=0xE9))
        self.assertEqual(dec.target, SelectorTarget.ANDROID)
        self.assertTrue(dec.write_flag)
        self.assertEqual(dec.new_flag, 0xE8)  # ONCE cleared, default Ubuntu preserved!
        self.assertEqual(dec.if_write_fails, SelectorTarget.MACOS)

        # Second boot with 0xE8 boots Ubuntu without writing.
        dec2 = sdam_select(SelectorInput(flag=0xE8))
        self.assertEqual(dec2.target, SelectorTarget.UBUNTU)
        self.assertFalse(dec2.write_flag)

        # 0xE3 (once-ubuntu, default-macos) consumes cleanly back to 0x00.
        dec3 = sdam_select(SelectorInput(flag=0xE3))
        self.assertEqual(dec3.target, SelectorTarget.UBUNTU)
        self.assertTrue(dec3.write_flag)
        self.assertEqual(dec3.new_flag, 0x00)

    def test_selector_guards_keys_and_windows_fallback(self) -> None:
        # Stock recovery/charging guard always routes to STOCK without writing.
        dec_rec = sdam_select(SelectorInput(bootmode_stock=True, flag=0xE3))
        self.assertEqual(dec_rec.target, SelectorTarget.STOCK)
        self.assertFalse(dec_rec.write_flag)

        # Vol-down enters FASTBOOT immediately.
        dec_fb = sdam_select(SelectorInput(key_down=True, flag=0xE4))
        self.assertEqual(dec_fb.target, SelectorTarget.FASTBOOT)
        self.assertFalse(dec_fb.write_flag)

        # Vol-up flip pairs: macOS->Android, Android->macOS, Ubuntu->macOS.
        self.assertEqual(sdam_select(SelectorInput(key_up=True, flag=0x00)).target, SelectorTarget.ANDROID)
        self.assertEqual(sdam_select(SelectorInput(key_up=True, flag=0xE4)).target, SelectorTarget.MACOS)
        self.assertEqual(sdam_select(SelectorInput(key_up=True, flag=0xE8)).target, SelectorTarget.MACOS)

        # Hand-written Windows DEFAULT code (0xEC) fails safe to MACOS.
        self.assertEqual(sdam_select(SelectorInput(flag=0xEC)).target, SelectorTarget.MACOS)

        # Foreign byte fails safe to MACOS without touching storage (Vol-up still reaches Android).
        dec_for = sdam_select(SelectorInput(flag=0xB1))
        self.assertEqual(dec_for.target, SelectorTarget.MACOS)
        self.assertFalse(dec_for.write_flag)
        self.assertEqual(sdam_select(SelectorInput(flag=0xB1, key_up=True)).target, SelectorTarget.ANDROID)

    def test_decision_record_freshness_handoff(self) -> None:
        rec = DecisionRecord(
            flag_read_ok=True,
            flag_read=0xE3,
            target=SelectorTarget.UBUNTU,
            key_up=False,
            key_down=False,
            wrote_flag=True,
            flag_now=0x00,
        )
        raw = rec.pack()
        self.assertEqual(len(raw), 48)
        # Fresh: live_flag matches flag_now (0x00) -> Ubuntu wins over config_default 'macos'.
        self.assertEqual(DecisionRecord.resolve_preferred(raw, live_flag=0x00, config_default="macos"), "ubuntu")
        # Stale: live_flag changed (e.g. direct fastboot boot without selector) -> falls back.
        self.assertEqual(DecisionRecord.resolve_preferred(raw, live_flag=0xE4, config_default="macos"), "macos")
        # Truncated or bad magic -> falls back.
        self.assertEqual(DecisionRecord.resolve_preferred(raw[:24], live_flag=0x00, config_default="macos"), "macos")


# ===========================================================================
# Suite C: Spec 02 Generic 64-byte Control Block (`OMBCv1`)
# ===========================================================================


class TestGenericControlBlock(unittest.TestCase):
    def test_pack_unpack_roundtrip_and_atomic_consume(self) -> None:
        blk = GenericControlBlock(
            flags=GCB_FLAG_USING_ROLLBACK,
            generation=7,
            guard_fail_count=1,
            guard_max_fails=2,
            once_id="ubuntu",
            default_id="macos",
            last_error_code=0x1004,
        )
        raw = blk.pack()
        self.assertEqual(len(raw), 64)

        decoded = GenericControlBlock.unpack(raw)
        self.assertEqual(decoded, blk)

        target, mutated = decoded.consume_once()
        self.assertEqual(target, "ubuntu")
        self.assertTrue(mutated)
        self.assertEqual(decoded.once_id, "")
        self.assertEqual(decoded.default_id, "macos")
        self.assertEqual(decoded.generation, 8)

        target2, mutated2 = decoded.consume_once()
        self.assertEqual(target2, "macos")
        self.assertFalse(mutated2)

    def test_corrupt_crc_and_bad_magic_refused(self) -> None:
        blk = GenericControlBlock(once_id="ubuntu", default_id="macos", flags=GCB_FLAG_LAST_FAILED)
        raw = bytearray(blk.pack())
        raw[20] ^= 0x01  # flip 1 bit in payload
        with self.assertRaises(ControlCorruptError):
            GenericControlBlock.unpack(bytes(raw))

        bad_magic = b"BADMAGIC" + blk.pack()[8:]
        with self.assertRaises(ControlCorruptError):
            GenericControlBlock.unpack(bad_magic)

    def test_all_zero_block_decodes_clean_baseline(self) -> None:
        blk = GenericControlBlock.unpack(b"\x00" * 64)
        self.assertEqual(blk.once_id, "")
        self.assertEqual(blk.default_id, "")
        self.assertEqual(blk.guard_fail_count, 0)


# ===========================================================================
# Suite D: Spec 02 Anti-Bootloop & Battery-Safe Health Guard FSM
# ===========================================================================


class TestAntiBootloopHealthGuard(unittest.TestCase):
    def test_exhaustive_guard_byte_ownership(self) -> None:
        for b in range(256):
            expected = (b == 0x00) or ((b & 0xF0) == 0x50)
            self.assertEqual(sdam_guard_ours(b), expected, f"0x{b:02x}")
            if not expected:
                dec = sdam_guard_next_action(b, has_rollback=True, usb_present=True)
                self.assertEqual(dec.action, GuardAction.FOREIGN_BYPASS)
                self.assertFalse(dec.write_byte)
                self.assertEqual(dec.next_byte, b)
                with self.assertRaises(ControlRefusedError):
                    sdam_guard_clear(b)

    def test_full_2_fail_rollback_then_usb_fastboot_halt(self) -> None:
        # Attempt 1: 0x00 -> 0x51 (NORMAL), fails before health milestone.
        # Attempt 2: 0x51 -> 0x56 (ROLLBACK), fails before health milestone.
        # Attempt 3: 0x56 -> 0x58 (HALT_FASTBOOT, count reset to 0 | LAST_FAILED).
        trace = simulate_guard_sequence(
            outcomes=["fail", "fail", "fail"],
            initial_byte=0x00,
            has_rollback=True,
            usb_present=True,
            battery_mv=3950,
        )
        self.assertEqual(len(trace), 3)
        self.assertEqual(trace[0]["action"], "NORMAL")
        self.assertEqual(trace[0]["byte_final"], "0x51")
        self.assertEqual(trace[1]["action"], "ROLLBACK")
        self.assertEqual(trace[1]["byte_final"], "0x56")
        self.assertEqual(trace[2]["action"], "HALT_FASTBOOT")
        self.assertEqual(trace[2]["byte_final"], "0x58")
        self.assertTrue(trace[2]["halted"])

        # Verify 0x58 does NOT lock out the next manual power-on!
        next_dec = sdam_guard_next_action(0x58, has_rollback=True, usb_present=False)
        self.assertEqual(next_dec.action, GuardAction.NORMAL)
        self.assertEqual(next_dec.next_byte, 0x51)

    def test_unplugged_or_low_battery_forces_clean_shutdown(self) -> None:
        # Unplugged with no rollback: fail #1 -> 0x51, fail #2 -> HALT_SHUTDOWN (0x58).
        dec_unplugged = sdam_guard_next_action(0x51, has_rollback=False, usb_present=False, battery_low_mv=4100)
        self.assertEqual(dec_unplugged.action, GuardAction.HALT_SHUTDOWN)
        self.assertEqual(dec_unplugged.next_byte, 0x58)

        # USB plugged in BUT battery critically low (< 3600 mV): MUST force SHUTDOWN, not Fastboot!
        dec_low_batt = sdam_guard_next_action(0x56, has_rollback=True, usb_present=True, battery_low_mv=3450)
        self.assertEqual(dec_low_batt.action, GuardAction.HALT_SHUTDOWN)
        self.assertEqual(dec_low_batt.next_byte, 0x58)

        # Boundary check: exactly 3600 mV with USB present allows FASTBOOT.
        dec_edge_ok = sdam_guard_next_action(0x56, has_rollback=True, usb_present=True, battery_low_mv=3600)
        self.assertEqual(dec_edge_ok.action, GuardAction.HALT_FASTBOOT)

    def test_rollback_recovery_healthy_disarms_to_clean(self) -> None:
        # Attempt 1 fails (0x00 -> 0x51); Attempt 2 boots rollback (0x51 -> 0x56) and reaches healthy -> 0x00!
        trace = simulate_guard_sequence(
            outcomes=["fail", "healthy"],
            initial_byte=0x00,
            has_rollback=True,
            usb_present=False,
        )
        self.assertEqual(len(trace), 2)
        self.assertEqual(trace[1]["action"], "ROLLBACK")
        self.assertEqual(trace[1]["byte_after_preos"], "0x56")
        self.assertEqual(trace[1]["byte_final"], "0x00")
        self.assertFalse(trace[1]["halted"])

    def test_guard_encode_decode_helpers(self) -> None:
        self.assertEqual(sdam_guard_encode(0, 0), 0x00)
        self.assertEqual(sdam_guard_encode(2, SDAM_GUARD_FLAG_ROLLBACK), 0x56)
        self.assertEqual(sdam_guard_encode(0, SDAM_GUARD_FLAG_LAST_FAIL), 0x58)
        self.assertEqual(sdam_guard_count(0x56), 2)
        self.assertEqual(sdam_guard_flags(0x56), SDAM_GUARD_FLAG_ROLLBACK)
        self.assertEqual(sdam_guard_clear(0x51), 0x00)


# ===========================================================================
# Suite E: CLI End-to-End Integration & Standard Exit Codes
# ===========================================================================


class TestCliIntegration(unittest.TestCase):
    def test_validator_cli_json_pass(self) -> None:
        proc = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "multiboot_validate.py"),
                str(REPO_ROOT / "examples" / "multiboot-arm64-tablet.toml"),
                "--json",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout)
        self.assertTrue(payload["valid"])
        self.assertEqual(payload["schema_version"], 1)

    def test_bootctl_sim_cli_refused_exit_code_3(self) -> None:
        proc = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "bootctl_sim.py"),
                "flag-apply",
                "--old",
                "0x00",
                "--req",
                "once-windows",
                "--json",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 3)
        payload = json.loads(proc.stdout)
        self.assertFalse(payload["ok"])

    def test_bootctl_sim_cli_guard_sim_json(self) -> None:
        proc = subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "bootctl_sim.py"),
                "guard-sim",
                "--sequence",
                "fail,fail,fail",
                "--has-rollback",
                "--battery-mv",
                "3400",
                "--usb",
                "--json",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout)
        self.assertEqual(payload["trace"][-1]["action"], "HALT_SHUTDOWN")


if __name__ == "__main__":
    unittest.main()
