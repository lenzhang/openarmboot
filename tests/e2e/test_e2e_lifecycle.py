#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenArmBoot Phase 4 (WP3) — End-to-End Lifecycle Conformance Suite.

Exercises the WHOLE reference stack on a per-test temp directory, in the real
boot lifecycle order:

  1. Manifest gate      — tools/armboot_validate.py (Spec 01 schema + semantics)
  2. Boot control       — native armbootctl (Spec 04) over a real 64-byte
                          OABCv1 esp-file control block (write + read-back verify)
  3. One-shot consume   — picker-sim (OpenArmBootPickerLib) consumes ONCE
                          atomically BEFORE any launch; default boots afterwards
  4. Anti-bootloop      — guard escalation 0x00 -> 0x51 -> 0x56 -> 0x58 and the
                          picker-side guard-commit-before-launch ordering
  5. Low battery        — < 3600 mV forces the SHUTDOWN halt override
  6. Spec 06 TUI        — scripted --non-interactive round trip + refused flow
  7. FAT32 (macOS)      — real hdiutil-mounted FAT32 volume hosting the control
                          file (guarded optional; never fails CI)

Everything is deterministic: independent temp state files per test, fake
timestamps inside picker-sim, no sleeps, no network. Binaries are discovered
via the OAB_ARMBOOTCTL / OAB_PICKER_SIM env overrides, defaulting to the
repo build/ directory; missing artifacts skip gracefully.

Run from the repo root:
    python3 -m unittest tests.e2e.test_e2e_lifecycle -v
or:
    python3 -m unittest discover -s tests/e2e -t .
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

VALIDATOR = REPO_ROOT / "tools" / "armboot_validate.py"
TUI = REPO_ROOT / "tools" / "startup_disk_tui.py"
EXAMPLES = (
    REPO_ROOT / "examples" / "armboot-minimal.toml",
    REPO_ROOT / "examples" / "armboot-arm64-tablet.toml",
)

PICKER_SIM_COMPILE_CMD = [
    "cc",
    "-std=c11",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-pedantic",
    "-Iinclude",
    "-Iedk2/OpenArmBootPkg/Library/OpenArmBootPickerLib",
    "tools/picker_sim.c",
    "edk2/OpenArmBootPkg/Library/OpenArmBootPickerLib/OpenArmBootPickerLib.c",
    "src/core/oab_core.c",
    "-o",
]


class TestE2ELifecycle(unittest.TestCase):
    """Full-spec lifecycle: manifest -> control CLI -> picker -> guard -> TUI."""

    @classmethod
    def setUpClass(cls) -> None:
        ctl = os.environ.get("OAB_ARMBOOTCTL") or str(REPO_ROOT / "build" / "armbootctl")
        if not (os.path.isfile(ctl) and os.access(ctl, os.X_OK)):
            raise unittest.SkipTest("run make cli first")
        cls.ctl_bin = ctl

        cls.sim_bin = None
        sim = os.environ.get("OAB_PICKER_SIM") or str(REPO_ROOT / "build" / "picker-sim")
        if os.path.isfile(sim) and os.access(sim, os.X_OK):
            cls.sim_bin = sim
        elif shutil.which("cc") is not None:
            build_dir = REPO_ROOT / "build"
            build_dir.mkdir(exist_ok=True)
            out = build_dir / "picker-sim"
            proc = subprocess.run(
                PICKER_SIM_COMPILE_CMD + [str(out)],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            if proc.returncode == 0 and out.is_file():
                cls.sim_bin = str(out)

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="oab-e2e-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)

    # ---- helpers ---------------------------------------------------------

    def ctl(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [self.ctl_bin, *args], capture_output=True, text=True, check=False
        )

    def ctl_json(self, *args: str) -> tuple[int, dict]:
        proc = self.ctl("--json", *args)
        payload = json.loads(proc.stdout) if proc.stdout.strip() else {}
        return proc.returncode, payload

    def ctl_esp(self, state: Path, *args: str) -> tuple[int, dict]:
        return self.ctl_json(
            "--backend", "esp-file", "--state-file", str(state), *args
        )

    def sim(self, *args: str) -> subprocess.CompletedProcess[str]:
        if self.sim_bin is None:
            self.skipTest("picker-sim unavailable (set OAB_PICKER_SIM or run make)")
        return subprocess.run(
            [self.sim_bin, *args], capture_output=True, text=True, check=False
        )

    def need_sim(self) -> None:
        if self.sim_bin is None:
            self.skipTest("picker-sim unavailable (set OAB_PICKER_SIM or build with cc)")

    @staticmethod
    def line_index(lines: list[str], prefix: str) -> int:
        for i, line in enumerate(lines):
            if line.startswith(prefix):
                return i
        return -1

    def test_cm5_cli_and_picker_share_control_file(self) -> None:
        self.need_sim()
        state = self.tmp / "oabc.bin"
        rc, control = self.ctl_esp(state, "next", "ubuntu")
        self.assertEqual(rc, 0)
        self.assertEqual(control["control"]["once"], "ubuntu")

        first = self.sim("--cm5", "--state-file", str(state), "--timeout", "0")
        self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
        lines = first.stdout.splitlines()
        self.assertGreaterEqual(self.line_index(lines, "event=control_write"), 0)
        self.assertIn("event=launch id=ubuntu", lines)
        self.assertLess(
            self.line_index(lines, "event=control_write"),
            self.line_index(lines, "event=launch id=ubuntu"),
        )

        rc, control = self.ctl_esp(state, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(control["control"]["once"], "none")
        self.assertEqual(self.ctl_esp(state, "health-confirm")[0], 0)
        second = self.sim("--cm5", "--state-file", str(state), "--timeout", "0")
        self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
        self.assertIn("event=launch id=raspios", second.stdout.splitlines())

    # ---- 1. manifest schema gate ----------------------------------------

    def test_01_manifest_schema_gate(self) -> None:
        for example in EXAMPLES:
            proc = subprocess.run(
                [sys.executable, str(VALIDATOR), str(example)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn("[VALID]", proc.stdout)

        good = self.tmp / "armboot.toml"
        good.write_text(
            'version = 1\n\n'
            '[boot]\n'
            'default = "linux"\n'
            'timeout = 3\n'
            'picker_mode = "text"\n'
            'guard_timeout_sec = 0\n\n'
            '[control]\n'
            'backend = "esp-file"\n'
            'esp_control_path = "EFI/OpenArmBoot/control.bin"\n\n'
            '[[entry]]\n'
            'id = "linux"\n'
            'title = "Linux (EFI Stub)"\n'
            'type = "linux"\n'
            'path = "Payloads/linux/vmlinuz"\n'
            'initrd = "Payloads/linux/initrd.img"\n\n'
            '[[entry]]\n'
            'id = "shutdown"\n'
            'title = "Power Off"\n'
            'type = "action"\n'
            'role = "tool"\n'
            'action = "shutdown"\n',
            encoding="utf-8",
        )
        proc = subprocess.run(
            [sys.executable, str(VALIDATOR), str(good), "--json"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        report = json.loads(proc.stdout)
        self.assertTrue(report["valid"])
        self.assertEqual(report["default_entry"], "linux")

        broken = self.tmp / "broken.toml"
        broken.write_text(
            'version = 1\n\n'
            '[boot]\n'
            'default = "does-not-exist"\n'
            'timeout = 3\n\n'
            '[[entry]]\n'
            'id = "linux"\n'
            'type = "linux"\n'
            'path = "Payloads/linux/vmlinuz"\n',
            encoding="utf-8",
        )
        proc = subprocess.run(
            [sys.executable, str(VALIDATOR), str(broken)],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("[INVALID]", proc.stdout)
        self.assertIn("does-not-exist", proc.stderr)

    # ---- 2. armbootctl boot control over esp-file ----------------------

    def test_02_armbootctl_boot_control_esp(self) -> None:
        state = self.tmp / "control.bin"

        rc, fresh = self.ctl_esp(state, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(fresh["control"]["default"], "manifest-default")
        self.assertEqual(fresh["control"]["once"], "none")
        self.assertEqual(fresh["control"]["effective_next"], "manifest-default")
        self.assertEqual(fresh["control"]["generation"], 0)
        self.assertEqual(fresh["guard"]["state"], "clean")
        self.assertEqual(fresh["guard"]["fail_count"], 0)

        rc, out = self.ctl_esp(state, "default", "ubuntu")
        self.assertEqual(rc, 0)
        self.assertEqual(out["control"]["default"], "ubuntu")
        # Read-back: a fresh status shows the persisted default.
        rc, readback = self.ctl_esp(state, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(readback["control"]["default"], "ubuntu")
        self.assertEqual(readback["control"]["effective_next"], "ubuntu")

        rc, out = self.ctl_esp(state, "next", "macos")
        self.assertEqual(rc, 0)
        self.assertEqual(out["control"]["once"], "macos")
        self.assertEqual(out["control"]["effective_next"], "macos")

        rc, out = self.ctl_esp(state, "clear-next")
        self.assertEqual(rc, 0)
        self.assertEqual(out["control"]["once"], "none")
        self.assertEqual(out["control"]["effective_next"], "ubuntu")

        rc, out = self.ctl_esp(state, "reset")
        self.assertEqual(rc, 0)
        self.assertEqual(out["control"]["default"], "manifest-default")
        self.assertEqual(out["control"]["effective_next"], "manifest-default")

        # --dry-run must not mutate the file bytes.
        before = state.read_bytes()
        rc, dry = self.ctl_esp(state, "--dry-run", "next", "windows")
        self.assertEqual(rc, 0)
        self.assertTrue(dry["dry_run"])
        self.assertEqual(dry["control"]["effective_next"], "windows")
        self.assertEqual(state.read_bytes(), before)

        # Corrupt cell (64 bytes of 0x41): exit 3 + structured error JSON.
        corrupt = self.tmp / "corrupt.bin"
        corrupt.write_bytes(b"\x41" * 64)
        rc, err = self.ctl_esp(corrupt, "status")
        self.assertEqual(rc, 3)
        self.assertFalse(err["ok"])
        self.assertEqual(err["error"], "corrupt_or_unreadable_esp_control")

        # Usage error exit-code mapping (Spec 04 §2.3 exit 1).
        self.assertEqual(self.ctl().returncode, 1)                     # no command
        self.assertEqual(self.ctl("--backend", "esp-file", "--state-file",
                                  str(state), "--json", "next").returncode, 1)
        self.assertEqual(self.ctl("--backend", "bogus", "status").returncode, 1)

    # ---- 3. picker one-shot atomic consume ------------------------------

    def test_03_picker_one_shot_consume(self) -> None:
        self.need_sim()
        state = self.tmp / "control.bin"

        # Pending ONCE = ubuntu written by the Spec 04 CLI.
        rc, out = self.ctl_esp(state, "next", "ubuntu")
        self.assertEqual(rc, 0)
        self.assertEqual(out["control"]["effective_next"], "ubuntu")

        # Silent immediate boot with the manifest default set to macos: the
        # one-shot must WIN over the default and be consumed before launch.
        proc = self.sim("--backend", "esp-file", "--state-file", str(state),
                        "--default", "macos", "--timeout", "0")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = proc.stdout.splitlines()
        self.assertIn("event=launch id=ubuntu", lines)
        self.assertIn("result=launch", lines)
        launch_i = self.line_index(lines, "event=launch")
        consume_i = self.line_index(lines, "event=control_write")
        self.assertGreater(consume_i, -1)
        self.assertGreater(launch_i, consume_i)  # consume write strictly before launch

        # The consume cleared ONCE: effective_next falls back to the default.
        rc, status = self.ctl_esp(state, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(status["control"]["once"], "none")
        self.assertEqual(status["control"]["effective_next"], status["control"]["default"])

        # The guarded ubuntu boot armed the health guard (0x51); confirm the
        # boot healthy so the next session boots normally again.
        rc, out = self.ctl_esp(state, "health-confirm")
        self.assertEqual(rc, 0)
        self.assertEqual(out["guard"]["fail_count"], 0)

        # Second boot: the (now cleared) control cell boots the DEFAULT ubuntu.
        proc = self.sim("--backend", "esp-file", "--state-file", str(state),
                        "--default", "ubuntu", "--timeout", "0")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        lines = proc.stdout.splitlines()
        self.assertIn("event=launch id=ubuntu", lines)
        self.assertIn("result=launch", lines)

        # Boot failure path: guard commits (control_write) BEFORE launch_failed
        # and the escalation count persists for the next boot.
        state2 = self.tmp / "control2.bin"
        proc = self.sim("--backend", "esp-file", "--state-file", str(state2),
                        "--default", "ubuntu", "--timeout", "0", "--fail-launch")
        self.assertEqual(proc.returncode, 4)  # documented sim exit for launch_failed
        lines = proc.stdout.splitlines()
        self.assertIn("event=launch_failed id=ubuntu", lines)
        self.assertIn("result=launch_failed", lines)
        self.assertLess(self.line_index(lines, "event=control_write"),
                        self.line_index(lines, "event=launch_failed"))
        rc, status = self.ctl_esp(state2, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(status["guard"]["fail_count"], 1)
        self.assertEqual(status["guard"]["state"], "armed_primary")
        self.assertEqual(status["control"]["once"], "none")

    # ---- 4. anti-bootloop escalation chain ------------------------------

    def test_04_anti_bootloop_escalation(self) -> None:
        sdam = ("--backend", "sdam-v2")

        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x00", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "NORMAL")
        self.assertTrue(step["write_byte"])
        self.assertEqual(step["next_hex"], "0x51")

        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x51",
                                 "--has-rollback", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "ROLLBACK")
        self.assertEqual(step["prev_count"], 1)
        self.assertEqual(step["next_hex"], "0x56")

        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x56", "--usb", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "HALT_FASTBOOT")
        self.assertEqual(step["prev_count"], 2)
        self.assertEqual(step["next_hex"], "0x58")  # count reset + LAST_FAIL

        # Low battery (< 3600 mV) overrides USB: shutdown wins over fastboot.
        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x56", "--usb",
                                 "--battery-mv", "3450", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "HALT_SHUTDOWN")
        self.assertEqual(step["next_hex"], "0x58")

        # Mirror the same escalation through the picker-sim sdam flavor: the
        # 0x58 commit happens BEFORE the power action (ordering on stdout).
        if self.sim_bin is not None:
            proc = self.sim("--backend", "sdam", "--mock-guard", "0x56",
                            "--mock-flag", "0x00", "--usb")
            self.assertEqual(proc.returncode, 0, proc.stderr)
            lines = proc.stdout.splitlines()
            self.assertIn("event=guard_write flag=0x00 guard=0x58", lines)
            self.assertIn("event=fastboot", lines)
            self.assertIn("result=fastboot", lines)
            self.assertLess(self.line_index(lines, "event=guard_write"),
                            self.line_index(lines, "event=fastboot"))

            proc = self.sim("--backend", "sdam", "--mock-guard", "0x56",
                            "--mock-flag", "0x00")
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("event=power_off", proc.stdout.splitlines())
            self.assertIn("result=shutdown", proc.stdout.splitlines())

    # ---- 5. low-battery shutdown override -------------------------------

    def test_05_low_battery_shutdown_override(self) -> None:
        sdam = ("--backend", "sdam-v2")

        # count >= 2, battery critically low, no USB -> SHUTDOWN halt.
        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x56",
                                 "--battery-mv", "3450", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "HALT_SHUTDOWN")
        self.assertEqual(step["next_hex"], "0x58")

        # Contrast: healthy battery + USB present -> FASTBOOT halt.
        rc, step = self.ctl_json(*sdam, "--mock-guard", "0x56",
                                 "--battery-mv", "4200", "--usb", "guard-step")
        self.assertEqual(rc, 0)
        self.assertEqual(step["action"], "HALT_FASTBOOT")
        self.assertEqual(step["next_hex"], "0x58")

    # ---- 6. Spec 06 TUI round trip --------------------------------------

    def test_06_startup_disk_tui_round_trip(self) -> None:
        state = self.tmp / "control.bin"
        script = "status\nnext ubuntu\nstatus\nclear-next\nstatus\nquit\n"
        proc = subprocess.run(
            [sys.executable, str(TUI), "--non-interactive",
             "--armbootctl", self.ctl_bin,
             "--backend", "esp-file", "--state-file", str(state)],
            input=script, capture_output=True, text=True, check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        records = [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]
        ops = [rec["op"] for rec in records]
        self.assertEqual(ops, ["status", "next", "status", "clear-next", "status", "quit"])
        by_op = {rec["op"]: rec for rec in records if rec["op"] in ("next", "clear-next")}
        self.assertTrue(by_op["next"]["ok"])
        self.assertEqual(by_op["next"]["stage"], "commit")
        self.assertEqual(by_op["next"]["effective_next"], "ubuntu")
        self.assertTrue(by_op["clear-next"]["ok"])
        self.assertEqual(by_op["clear-next"]["effective_next"], "manifest-default")

        # The state file itself: ubuntu pending was written, then cleared.
        rc, status = self.ctl_esp(state, "status")
        self.assertEqual(rc, 0)
        self.assertEqual(status["control"]["once"], "none")
        self.assertEqual(status["control"]["effective_next"], "manifest-default")

        # Refused flow: corrupt control cell -> TUI surfaces exit 3 and the
        # process passes the Spec 04 code through (exit 3).
        corrupt = self.tmp / "corrupt.bin"
        corrupt.write_bytes(b"\x41" * 64)
        proc = subprocess.run(
            [sys.executable, str(TUI), "--non-interactive",
             "--armbootctl", self.ctl_bin,
             "--backend", "esp-file", "--state-file", str(corrupt)],
            input="status\nquit\n", capture_output=True, text=True, check=False,
        )
        self.assertEqual(proc.returncode, 3)
        records = [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]
        status_rec = next(rec for rec in records if rec["op"] == "status")
        self.assertEqual(status_rec["exit_code"], 3)
        self.assertFalse(status_rec["ok"])

    # ---- 7. full lifecycle on a real FAT32 volume (macOS, optional) ------

    def test_07_full_lifecycle_fat32(self) -> None:
        if sys.platform != "darwin":
            self.skipTest("hdiutil flow is macOS-only")
        hdiutil = "/usr/bin/hdiutil"
        if not os.path.isfile(hdiutil):
            self.skipTest("hdiutil not available")

        image = self.tmp / "e2e.dmg"
        mount = None
        try:
            proc = subprocess.run(
                [hdiutil, "create", "-size", "4m", "-fs", "FAT32",
                 "-volname", "OABE2E", "-o", str(image)],
                capture_output=True, text=True, check=False,
            )
            if proc.returncode != 0:
                self.skipTest(f"hdiutil create failed: {proc.stderr}")

            proc = subprocess.run(
                [hdiutil, "attach", "-nobrowse", str(image)],
                capture_output=True, text=True, check=False,
            )
            if proc.returncode != 0:
                self.skipTest(f"hdiutil attach failed: {proc.stderr}")
            mount = proc.stdout.strip().splitlines()[-1].split("\t")[-1].strip()
            if not mount or not os.path.isdir(mount):
                self.skipTest("hdiutil reported no usable mount point")

            state = Path(mount) / "control.bin"
            rc, out = self.ctl_esp(state, "default", "ubuntu")
            self.assertEqual(rc, 0)
            self.assertEqual(out["control"]["default"], "ubuntu")
            rc, out = self.ctl_esp(state, "next", "ubuntu")
            self.assertEqual(rc, 0)
            self.assertEqual(out["control"]["effective_next"], "ubuntu")

            if self.sim_bin is not None:
                proc = self.sim("--backend", "esp-file",
                                "--state-file", str(state), "--timeout", "0")
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertIn("event=launch id=ubuntu", proc.stdout.splitlines())
                rc, status = self.ctl_esp(state, "status")
                self.assertEqual(rc, 0)
                self.assertEqual(status["control"]["once"], "none")
        finally:
            if mount is not None:
                subprocess.run([hdiutil, "detach", mount],
                               capture_output=True, text=True, check=False)


if __name__ == "__main__":
    unittest.main(verbosity=2)
