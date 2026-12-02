#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenMultiBoot Spec 06 Startup Disk Companion TUI conformance tests.

Exercises `tools/startup_disk_tui.py` against a FAKE `multibootctl` written at
test time that emulates the Spec 04 contract subset in-memory:

  - state file JSON: {"default": "macos", "once": "none"};
  - supports --json / --dry-run / --backend / --state-file with
    status | list | next | default | clear-next | reset;
  - appends every argv to a side log for assertion of the exact IPC sequence;
  - testable failure behaviors via env vars: FAKE_MBCTL_FAIL_NEXT,
    FAKE_MBCTL_EXIT, FAKE_MBCTL_REFUSE_DEFAULT, FAKE_MBCTL_MISMATCH,
    FAKE_MBCTL_CORRUPT_JSON.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools import startup_disk_tui  # noqa: E402

TUI_PATH = REPO_ROOT / "tools" / "startup_disk_tui.py"

FAKE_CTL_SOURCE = '''#!/usr/bin/env python3
"""Fake multibootctl implementing the Spec 04 contract subset for tests."""
import json
import os
import sys

STATE_PATH = os.environ.get("MBCTL_STATE", "")
LOG_PATH = os.environ.get("MBCTL_LOG", "")


def log_call():
    if LOG_PATH:
        with open(LOG_PATH, "a", encoding="utf-8") as fh:
            fh.write(json.dumps({"argv": sys.argv[1:]}) + "\\n")


def load_state():
    state = {"default": "macos", "once": "none"}
    if STATE_PATH and os.path.isfile(STATE_PATH):
        try:
            with open(STATE_PATH, encoding="utf-8") as fh:
                data = json.load(fh)
            if isinstance(data, dict):
                state.update(data)
        except ValueError:
            pass
    return state


def save_state(state):
    if STATE_PATH:
        with open(STATE_PATH, "w", encoding="utf-8") as fh:
            json.dump(state, fh)


def emit(obj):
    if os.environ.get("FAKE_MBCTL_CORRUPT_JSON") == "1":
        sys.stdout.write(":::not-json{{{garbage}}}:::\\n")
        return
    sys.stdout.write(json.dumps(obj, indent=2) + "\\n")


def status_payload(state, dry):
    once = state.get("once", "none")
    default = state.get("default", "macos")
    effective = once if once != "none" else default
    return {
        "schema_version": 1,
        "backend": "esp-file",
        "dry_run": dry,
        "control": {
            "owned": True,
            "default": default,
            "once": once,
            "effective_next": effective,
        },
        "guard": {
            "owned": True,
            "state": "clean",
            "fail_count": 0,
            "using_rollback": False,
            "last_failed": False,
        },
    }


def list_payload(state):
    return {
        "schema_version": 1,
        "manifest_path": "/EFI/OpenMultiBoot/multiboot.toml",
        "default": state.get("default", "macos"),
        "entries": [
            {"id": "macos", "title": "macOS (Native)", "type": "xnu",
             "role": "primary", "available": True, "running": True, "guarded": True},
            {"id": "android", "title": "Android / HyperOS", "type": "action",
             "role": "primary", "available": True, "running": False, "guarded": False},
            {"id": "ubuntu", "title": "Ubuntu ARM64", "type": "efi",
             "role": "primary", "available": True, "running": False, "guarded": False},
        ],
    }


def fail(code, error):
    emit({"schema_version": 1, "ok": False, "error": error})
    sys.stderr.write("multibootctl: " + error + "\\n")
    return code


def parse(argv):
    dry = False
    cmd = None
    arg = None
    i = 0
    while i < len(argv):
        tok = argv[i]
        if tok == "--json":
            pass
        elif tok == "--dry-run":
            dry = True
        elif tok in ("--backend", "--state-file", "--mock-byte", "--mock-guard", "--battery-mv"):
            i += 1
        elif tok.startswith("-"):
            return None, None, dry, "unknown option " + tok
        elif cmd is None:
            cmd = tok
        elif arg is None:
            arg = tok
        i += 1
    return cmd, arg, dry, None


def main():
    log_call()
    cmd, arg, dry, err = parse(sys.argv[1:])
    if cmd is None:
        return fail(1, err or "missing command")

    forced = os.environ.get("FAKE_MBCTL_EXIT")
    if forced:
        code = int(forced)
        reason = "permission denied (write gate closed)" if code == 4 else "forced failure"
        return fail(code, reason)

    state = load_state()
    mismatch = os.environ.get("FAKE_MBCTL_MISMATCH") == "1"

    if cmd in ("status", "guard-status"):
        emit(status_payload(state, dry))
        return 0
    if cmd == "list":
        emit(list_payload(state))
        return 0
    if cmd == "next":
        fail_next = os.environ.get("FAKE_MBCTL_FAIL_NEXT")
        if fail_next:
            return fail(int(fail_next), "request refused (foreign byte or reserved target)")
        if arg is None:
            return fail(1, "next requires <id>")
        state["once"] = "macos" if mismatch else arg
        if not dry:
            save_state(state)
        emit(status_payload(state, dry))
        return 0
    if cmd == "default":
        refused = [x for x in os.environ.get("FAKE_MBCTL_REFUSE_DEFAULT", "").split(",") if x]
        if arg in refused:
            return fail(3, "request refused (foreign byte or reserved target)")
        if arg is None:
            return fail(1, "default requires <id>")
        state["default"] = "android" if mismatch else arg
        if not dry:
            save_state(state)
        emit(status_payload(state, dry))
        return 0
    if cmd == "clear-next":
        state["once"] = "ubuntu" if mismatch else "none"
        if not dry:
            save_state(state)
        emit(status_payload(state, dry))
        return 0
    if cmd == "reset":
        state["once"] = "none"
        state["default"] = "android" if mismatch else state.get("default", "macos")
        if not dry:
            save_state(state)
        emit(status_payload(state, dry))
        return 0
    return fail(1, "unknown command " + str(cmd))


if __name__ == "__main__":
    raise SystemExit(main())
'''


class FakeCtlFixture:
    """Temporary fake multibootctl + JSON state file + argv side log."""

    def __init__(self, initial_state: dict[str, Any] | None = None) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        tmp = Path(self._tmp.name)
        self.ctl = tmp / "fake_multibootctl"
        self.ctl.write_text(FAKE_CTL_SOURCE, encoding="utf-8")
        os.chmod(self.ctl, 0o755)
        self.state = tmp / "state.json"
        state = initial_state or {"default": "macos", "once": "none"}
        self.state.write_text(json.dumps(state), encoding="utf-8")
        self.log = tmp / "argv.log"

    def cleanup(self) -> None:
        self._tmp.cleanup()

    def env(self, overrides: dict[str, str] | None = None) -> dict[str, str]:
        env = dict(os.environ)
        env["MBCTL_STATE"] = str(self.state)
        env["MBCTL_LOG"] = str(self.log)
        env.update(overrides or {})
        return env

    def calls(self) -> list[list[str]]:
        """Every argv the fake actually received, in order."""
        calls: list[list[str]] = []
        if self.log.is_file():
            for line in self.log.read_text(encoding="utf-8").splitlines():
                if line.strip():
                    calls.append(json.loads(line)["argv"])
        return calls

    def read_state(self) -> dict[str, Any]:
        return json.loads(self.state.read_text(encoding="utf-8"))


def run_tui(
    fixture: FakeCtlFixture,
    extra_args: list[str],
    stdin_text: str | None = None,
    env_overrides: dict[str, str] | None = None,
) -> subprocess.CompletedProcess[str]:
    cmd = [
        sys.executable,
        str(TUI_PATH),
        "--multibootctl", str(fixture.ctl),
        "--state-file", str(fixture.state),
        *extra_args,
    ]
    return subprocess.run(
        cmd,
        input=stdin_text,
        capture_output=True,
        text=True,
        env=fixture.env(env_overrides),
        timeout=30,
    )


def script_session(stdin_text: str, fixture: FakeCtlFixture, **kw: Any) -> subprocess.CompletedProcess[str]:
    return run_tui(fixture, ["--non-interactive"], stdin_text, **kw)


def parse_json_lines(stdout: str) -> list[dict[str, Any]]:
    records = []
    for line in stdout.splitlines():
        line = line.strip()
        if line.startswith("{"):
            records.append(json.loads(line))
    return records


class TestStartupDiskTui(unittest.TestCase):
    def setUp(self) -> None:
        self.fixture = FakeCtlFixture()
        self.addCleanup(self.fixture.cleanup)

    # -- 1. status passthrough -------------------------------------------------
    def test_status_passthrough_surfaces_effective_next(self) -> None:
        proc = script_session("status\nquit\n", self.fixture)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        records = parse_json_lines(proc.stdout)
        status_recs = [r for r in records if r["op"] == "status"]
        self.assertEqual(len(status_recs), 1)
        self.assertTrue(status_recs[0]["ok"])
        control = status_recs[0]["payload"]["control"]
        self.assertEqual(control["effective_next"], "macos")
        self.assertEqual(status_recs[0]["effective_next"], "macos")
        self.assertEqual(status_recs[0]["payload"]["schema_version"], 1)

    # -- 2. dry-run precedes the real write; read-back follows -----------------
    def test_next_runs_dryrun_then_real_write_then_readback(self) -> None:
        proc = script_session("next ubuntu\nquit\n", self.fixture)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        calls = self.fixture.calls()
        next_idx = [i for i, argv in enumerate(calls) if "next" in argv]
        self.assertGreaterEqual(len(next_idx), 2, calls)
        dry_idx, real_idx = next_idx[0], next_idx[-1]
        self.assertIn("--dry-run", calls[dry_idx])
        self.assertNotIn("--dry-run", calls[real_idx])
        status_idx = [i for i, argv in enumerate(calls) if "status" in argv]
        self.assertTrue(status_idx, "read-back status invocation missing")
        self.assertGreater(status_idx[-1], real_idx)

    # -- 3. state actually flips; later status reflects it ----------------------
    def test_one_shot_state_flips_and_status_reflects_it(self) -> None:
        proc = script_session("next ubuntu\nquit\n", self.fixture)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(self.fixture.read_state()["once"], "ubuntu")
        proc2 = script_session("status\nquit\n", self.fixture)
        self.assertEqual(proc2.returncode, 0, proc2.stderr)
        rec = parse_json_lines(proc2.stdout)[0]
        self.assertEqual(rec["payload"]["control"]["effective_next"], "ubuntu")

    # -- 4. policy refusal: exit 3, no writes/read-back after refusal -----------
    def test_policy_refusal_exit_3_aborts_without_extra_writes(self) -> None:
        proc = script_session(
            "next ubuntu\nquit\n",
            self.fixture,
            env_overrides={"FAKE_MBCTL_FAIL_NEXT": "3"},
        )
        self.assertEqual(proc.returncode, 3)
        combined = proc.stdout + proc.stderr
        self.assertIn("refusal", combined)
        self.assertIn("策略拒写", combined)
        calls = self.fixture.calls()
        self.assertEqual(len(calls), 1, calls)
        self.assertIn("--dry-run", calls[0])
        self.assertNotIn("status", calls[0])

    # -- 5. privilege denial: exit 4, guidance, never self-escalates ------------
    def test_privilege_denial_exit_4_guidance_no_self_escalation(self) -> None:
        proc = script_session(
            "next ubuntu\nquit\n",
            self.fixture,
            env_overrides={"FAKE_MBCTL_EXIT": "4"},
        )
        self.assertEqual(proc.returncode, 4)
        combined = proc.stdout + proc.stderr
        self.assertTrue(
            any(word in combined for word in ("sudo", "polkit", "privilege", "权限")),
            combined,
        )
        for argv in self.fixture.calls():
            self.assertNotIn("sudo", argv)
            self.assertNotIn("pkexec", argv)

    # -- 6. read-back mismatch: exit 5 with verification alert -------------------
    def test_readback_mismatch_exits_5_with_alert(self) -> None:
        proc = script_session(
            "next ubuntu\nquit\n",
            self.fixture,
            env_overrides={"FAKE_MBCTL_MISMATCH": "1"},
        )
        self.assertEqual(proc.returncode, 5)
        combined = proc.stdout + proc.stderr
        self.assertIn("verification", combined)
        self.assertIn("读回", combined)
        self.assertIn("mismatch", combined)
        self.assertIn("reboot forbidden", combined)

    # -- 7. corrupt JSON stdout: CLI bug, nonzero exit ---------------------------
    def test_corrupt_json_stdout_is_a_cli_bug(self) -> None:
        proc = script_session(
            "status\nquit\n",
            self.fixture,
            env_overrides={"FAKE_MBCTL_CORRUPT_JSON": "1"},
        )
        self.assertIn(proc.returncode, (1, 2))
        combined = proc.stdout + proc.stderr
        self.assertIn("JSON", combined)
        self.assertIn("unparseable", combined)

    # -- 8. scripted session end-to-end; never reboots ---------------------------
    def test_noninteractive_scripted_session(self) -> None:
        proc = script_session("status\nnext ubuntu\nstatus\nquit\n", self.fixture)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        records = parse_json_lines(proc.stdout)
        self.assertTrue(all(r["ok"] for r in records), records)
        self.assertEqual(self.fixture.read_state()["once"], "ubuntu")
        for argv in self.fixture.calls():
            self.assertNotIn("--reboot", argv)

    # -- 9. reserved default target is refused with exit 3 -----------------------
    def test_default_reserved_target_refused(self) -> None:
        proc = script_session(
            "default windows\nquit\n",
            self.fixture,
            env_overrides={"FAKE_MBCTL_REFUSE_DEFAULT": "windows"},
        )
        self.assertEqual(proc.returncode, 3)
        combined = proc.stdout + proc.stderr
        self.assertIn("refused", combined)

    # -- 10. clear-next resets ONCE with read-back verification ------------------
    def test_clear_next_resets_once_with_readback(self) -> None:
        fixture = FakeCtlFixture({"default": "macos", "once": "ubuntu"})
        self.addCleanup(fixture.cleanup)
        proc = script_session("clear-next\nquit\n", fixture)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(fixture.read_state()["once"], "none")
        rec = parse_json_lines(proc.stdout)[0]
        self.assertEqual(rec["op"], "clear-next")
        self.assertEqual(rec["exit_code"], 0)
        self.assertEqual(rec["effective_next"], "macos")

    # -- extras ------------------------------------------------------------------
    def test_empty_stdin_exits_0(self) -> None:
        proc = script_session("", self.fixture)
        self.assertEqual(proc.returncode, 0)

    def test_oneshot_positional_status(self) -> None:
        proc = run_tui(self.fixture, ["status"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        rec = parse_json_lines(proc.stdout)[0]
        self.assertEqual(rec["op"], "status")
        self.assertTrue(rec["ok"])

    def test_missing_target_is_usage_error(self) -> None:
        proc = script_session("next\nquit\n", self.fixture)
        self.assertEqual(proc.returncode, 1)
        self.assertEqual(self.fixture.calls(), [])

    def test_interactive_next_with_confirmation(self) -> None:
        proc = run_tui(self.fixture, [], "next ubuntu\ny\nquit\n")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("计划变更", proc.stdout)
        self.assertIn("dry-run preview", proc.stdout)
        self.assertEqual(self.fixture.read_state()["once"], "ubuntu")

    def test_build_argv_base_shape(self) -> None:
        opts = startup_disk_tui.CtlOptions(backend="esp-file", state_file="ctrl.bin")
        argv = startup_disk_tui.build_argv("ctlbin", opts, ["next", "ubuntu"], dry_run=True)
        self.assertEqual(
            argv,
            [
                "ctlbin", "--json", "--dry-run",
                "--backend", "esp-file", "--state-file", "ctrl.bin",
                "next", "ubuntu",
            ],
        )


if __name__ == "__main__":
    unittest.main()
