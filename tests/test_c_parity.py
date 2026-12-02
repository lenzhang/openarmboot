#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
Cross-Language Bit-Exact Parity & Native C11 `multibootctl` Conformance Suite.

Verifies 100% bit-exact equivalence between:
  - Freestanding C11 core headers/library (`include/openmultiboot/`, `src/core/omb_core.c`)
  - Python Spec 02 reference simulator (`tools/bootctl_sim.py`)
And exercises the native C11 `multibootctl` CLI across SDAM v2 mock and real
file-backed 64-byte `OMBCv1` (`esp-file`) backends.
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bootctl_sim import (  # noqa: E402
    ControlRefusedError,
    DecisionRecord,
    GCB_FLAG_USING_ROLLBACK,
    GenericControlBlock,
    SelectorTarget,
    sdam_flag_apply,
    sdam_flag_decode,
    sdam_flag_ours,
    sdam_guard_next_action,
    sdam_guard_ours,
)

BUILD_DIR = REPO_ROOT / "build"
TEST_CORE_BIN = BUILD_DIR / "test_core_c11"
MULTIBOOTCTL_BIN = BUILD_DIR / "multibootctl"


def _ensure_c_artifacts() -> None:
    if TEST_CORE_BIN.is_file() and MULTIBOOTCTL_BIN.is_file():
        return
    if shutil.which("make") is None or shutil.which("cc") is None:
        raise unittest.SkipTest("C toolchain (make/cc) not available")
    proc = subprocess.run(
        ["make", "all", "build/test_core_c11"],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"make failed:\n{proc.stdout}\n{proc.stderr}")


class TestC11PythonBitExactParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        _ensure_c_artifacts()
        proc = subprocess.run(
            [str(TEST_CORE_BIN), "--dump-parity-vectors"],
            capture_output=True,
            text=True,
            check=True,
        )
        cls.vectors = json.loads(proc.stdout)

    def test_c11_self_tests_pass(self) -> None:
        proc = subprocess.run(
            [str(TEST_CORE_BIN)],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("ALL PASS", proc.stdout)

    def test_256x10_bootflag_parity(self) -> None:
        rows = self.vectors["bootflag"]
        self.assertEqual(len(rows), 256)
        for row in rows:
            v = row["v"]
            py_ours = sdam_flag_ours(v)
            self.assertEqual(bool(row["ours"]), py_ours, f"ours mismatch at 0x{v:02x}")
            if py_ours:
                o, d = sdam_flag_decode(v)
                self.assertEqual(row["dec_rc"], 0)
                self.assertEqual(row["once"], int(o), f"once mismatch at 0x{v:02x}")
                self.assertEqual(row["def"], int(d), f"def mismatch at 0x{v:02x}")
            else:
                self.assertEqual(row["dec_rc"], -1)

            for req_idx, c_out in enumerate(row["apply"], start=1):
                try:
                    py_out = sdam_flag_apply(v, req_idx)
                except ControlRefusedError:
                    py_out = -1
                self.assertEqual(
                    c_out,
                    py_out,
                    f"apply mismatch for v=0x{v:02x} req={req_idx}: C={c_out} vs Py={py_out}",
                )

    def test_256_guard_fsm_parity(self) -> None:
        rows = self.vectors["guard"]
        self.assertEqual(len(rows), 256)
        for row in rows:
            v = row["v"]
            self.assertEqual(bool(row["ours"]), sdam_guard_ours(v), f"guard ours 0x{v:02x}")

            cases = [
                ("usb_rb", True, True, 3950),
                ("low", True, True, 3450),
                ("norb", False, False, 0),
            ]
            for key, has_rb, usb, batt in cases:
                d = sdam_guard_next_action(v, has_rollback=has_rb, usb_present=usb, battery_low_mv=batt)
                self.assertEqual(
                    row[key],
                    [int(d.action), int(d.write_byte), d.next_byte],
                    f"guard mismatch {key} at 0x{v:02x}",
                )

    def test_decision_record_and_ombc_v1_wire_bytes_identical(self) -> None:
        py_rec = DecisionRecord(
            flag_read_ok=True,
            flag_read=0xE3,
            target=SelectorTarget.UBUNTU,
            key_up=False,
            key_down=False,
            wrote_flag=True,
            flag_now=0x00,
        ).pack()
        self.assertEqual(self.vectors["decision_record_hex"], py_rec.hex())

        py_blk = GenericControlBlock(
            flags=GCB_FLAG_USING_ROLLBACK,
            generation=7,
            guard_fail_count=1,
            guard_max_fails=2,
            once_id="ubuntu",
            default_id="macos",
            last_error_code=0x1004,
        ).pack()
        self.assertEqual(self.vectors["ombc_v1_hex"], py_blk.hex())


class TestNativeMultibootctlCli(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        _ensure_c_artifacts()

    def _run(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [str(MULTIBOOTCTL_BIN), *args],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_sdam_json_status_and_mutations(self) -> None:
        p = self._run("--backend", "sdam-v2", "--mock-byte", "0xE3", "--mock-guard", "0x51", "--json", "status")
        self.assertEqual(p.returncode, 0, p.stderr)
        data = json.loads(p.stdout)
        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["control"]["once"], "ubuntu")
        self.assertEqual(data["control"]["default"], "macos")
        self.assertEqual(data["guard"]["state"], "armed_primary")
        self.assertEqual(data["guard"]["fail_count"], 1)

        # Health confirm disarms 0x51 -> 0x00
        p2 = self._run("--backend", "sdam-v2", "--mock-guard", "0x51", "--json", "health-confirm")
        self.assertEqual(p2.returncode, 0, p2.stderr)
        data2 = json.loads(p2.stdout)
        self.assertEqual(data2["guard"]["raw_hex"], "0x00")
        self.assertEqual(data2["guard"]["state"], "clean")

    def test_sdam_refuses_foreign_and_windows_with_exit_3(self) -> None:
        p_win = self._run("--backend", "sdam-v2", "--json", "next", "windows")
        self.assertEqual(p_win.returncode, 3)

        p_for = self._run("--backend", "sdam-v2", "--mock-byte", "0xB1", "--json", "next", "android")
        self.assertEqual(p_for.returncode, 3)

        p_gfor = self._run("--backend", "sdam-v2", "--mock-guard", "0xB1", "--json", "health-confirm")
        self.assertEqual(p_gfor.returncode, 3)

    def test_esp_file_backend_write_readback_and_corrupt_refusal(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            ctrl_path = Path(tmp) / "control.bin"
            p1 = self._run("--backend", "esp-file", "--state-file", str(ctrl_path), "--json", "default", "macos")
            self.assertEqual(p1.returncode, 0, p1.stderr)
            p2 = self._run("--backend", "esp-file", "--state-file", str(ctrl_path), "--json", "next", "ubuntu")
            self.assertEqual(p2.returncode, 0, p2.stderr)

            # Verify Python GenericControlBlock can unpack the exact file written by C11 multibootctl!
            blk = GenericControlBlock.unpack(ctrl_path.read_bytes())
            self.assertEqual(blk.default_id, "macos")
            self.assertEqual(blk.once_id, "ubuntu")
            self.assertEqual(blk.generation, 2)

            # Corrupt 1 bit on disk -> multibootctl MUST refuse with exit 3!
            corrupt = bytearray(ctrl_path.read_bytes())
            corrupt[22] ^= 0x80
            ctrl_path.write_bytes(bytes(corrupt))
            p_bad = self._run("--backend", "esp-file", "--state-file", str(ctrl_path), "--json", "status")
            self.assertEqual(p_bad.returncode, 3)


if __name__ == "__main__":
    unittest.main()
