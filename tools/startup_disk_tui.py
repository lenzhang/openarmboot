#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenMultiBoot Spec 06 Reference Startup Disk Companion TUI (zero-dependency,
Python 3.11+ stdlib only) driving boot control EXCLUSIVELY through the Spec 04
`multibootctl` JSON contract (see `spec/v1.0/06-startup-disk-api.md`).

  - Privilege separation: never writes raw control storage; never invokes
    sudo/pkexec/osascript; exit 4 yields per-OS guidance, no retry loop.
  - Double contract: every mutation runs a `--dry-run --json` preflight (exit
    0 required first) and a fresh `status --json` read-back verification of
    `control.effective_next` against the user's intent.
  - Spec 04 exit codes 0..5 pass through 1:1; a read-back mismatch yields
    exit 5 and forbids reboot until a fresh consistent `status` is observed.
  - The CLI's `--reboot` is never used; after verification the panel prints
    an OS-native restart hint only (the reference TUI never reboots).

Modes: interactive line menu (plain stdin/stdout, no curses), scripted
`--non-interactive` (one command per stdin line, compact JSON-line results on
stdout, never confirms, never reboots), or one-shot of a positional command.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass
from typing import Any

# Spec 06 §6.3: TUI exit codes pass through the Spec 04 §2.3 codes 0..5.
EXIT_OK = 0
EXIT_USAGE = 1
EXIT_BACKEND = 2
EXIT_REFUSED = 3
EXIT_PRIVILEGE = 4
EXIT_VERIFY = 5

CTL_TIMEOUT_SEC = 30
MUTATION_COMMANDS = ("next", "default", "clear-next", "reset")
READ_COMMANDS = ("status", "guard-status", "list")
QUIT_COMMANDS = ("quit", "q")

REBOOT_FORBIDDEN_NOTICE = (
    "!! Spec 06: 读回校验不匹配 (read-back verification mismatch) —— 在获得一次全新且"
    "一致的 `status` 读回验证之前，MUST NOT 提供或自动触发重启 (reboot forbidden)。"
)


class TuiError(Exception):
    """Terminal panel failure (usage error or CLI bug); carries a Spec 06 exit code."""

    def __init__(self, message: str, exit_code: int = EXIT_USAGE) -> None:
        super().__init__(message)
        self.exit_code = exit_code


@dataclass(frozen=True)
class CtlOptions:
    """Immutable pass-through options forwarded to `multibootctl` (Spec 06 §3.1)."""

    backend: str | None = None
    state_file: str | None = None


@dataclass(frozen=True)
class CtlResult:
    """Outcome of one `multibootctl --json` invocation."""

    exit_code: int
    payload: dict[str, Any] | None
    stdout: str
    stderr: str
    argv: list[str]


def find_multibootctl(explicit: str | None = None) -> str:
    """Locate the Spec 04 CLI: --multibootctl > $MULTIBOOTCTL > ./build > PATH."""
    if explicit:
        if os.path.isfile(explicit) and os.access(explicit, os.X_OK):
            return explicit
        raise TuiError(f"--multibootctl path is not an executable file: {explicit}")
    env_path = os.environ.get("MULTIBOOTCTL")
    if env_path:
        return env_path
    local = os.path.join("build", "multibootctl")
    if os.path.isfile(local) and os.access(local, os.X_OK):
        return local
    found = shutil.which("multibootctl")
    if found:
        return found
    raise TuiError(
        "multibootctl not found; pass --multibootctl PATH or set the MULTIBOOTCTL env var"
    )


def build_argv(ctl: str, opts: CtlOptions, cmd: list[str], dry_run: bool = False) -> list[str]:
    """Compose the IPC argv: [ctl, --json] + pass-through options + command."""
    argv = [ctl, "--json"]
    if dry_run:
        argv.append("--dry-run")
    if opts.backend:
        argv += ["--backend", opts.backend]
    if opts.state_file:
        argv += ["--state-file", opts.state_file]
    argv += list(cmd)
    return argv


def parse_ctl_json(stdout: str) -> dict[str, Any] | None:
    """Parse EXACTLY ONE JSON object with schema_version == 1 (Spec 06 §3.1).

    Unknown extra fields are ignored (forward compatibility, §3.3). Missing or
    wrongly-typed `schema_version`, or non-JSON stdout, is treated as a CLI bug.
    """
    text = stdout.strip()
    if not text:
        return None
    try:
        obj = json.loads(text)
    except ValueError as exc:
        raise TuiError(
            f"multibootctl emitted unparseable JSON on stdout (CLI bug): {exc}"
        ) from exc
    if not isinstance(obj, dict):
        raise TuiError("multibootctl stdout is not a single JSON object (CLI bug)")
    schema_version = obj.get("schema_version")
    if isinstance(schema_version, bool) or not isinstance(schema_version, int) or schema_version != 1:
        raise TuiError(
            f"multibootctl JSON missing or invalid schema_version: {schema_version!r} (CLI bug)"
        )
    return obj


def run_ctl(ctl: str, opts: CtlOptions, cmd: list[str], dry_run: bool = False) -> CtlResult:
    """Spawn the authorized `multibootctl` entry point and parse its JSON stdout."""
    argv = build_argv(ctl, opts, cmd, dry_run)
    try:
        proc = subprocess.run(
            argv, capture_output=True, text=True, timeout=CTL_TIMEOUT_SEC
        )
    except subprocess.TimeoutExpired as exc:
        raise TuiError(f"multibootctl timed out after {CTL_TIMEOUT_SEC}s: {cmd}", EXIT_BACKEND) from exc
    payload = parse_ctl_json(proc.stdout)
    return CtlResult(proc.returncode, payload, proc.stdout, proc.stderr, argv)


def control_of(result: CtlResult) -> dict[str, Any]:
    """Extract the `control` object from a parsed status payload."""
    if result.payload is None:
        raise TuiError("multibootctl produced no JSON payload for status read-back")
    control = result.payload.get("control")
    if not isinstance(control, dict):
        raise TuiError("multibootctl status JSON is missing the 'control' object")
    return control


def privilege_guidance() -> str:
    """Spec 06 §2.2: exit-4 guidance; never auto-escalate, never auto-retry."""
    plat = sys.platform
    if plat.startswith("linux"):
        return (
            "权限不足 / 写门禁未开 (exit 4): 请经 sudo 或 polkit (pkexec) 授权后再次发起。\n"
            "示例: sudo multibootctl <command>\n"
            "本面板不会自动调用 sudo/pkexec，也不会自动重试 (no automatic retry)。"
        )
    if plat == "darwin":
        return (
            "权限不足 / 写门禁未开 (exit 4): 控制写入需经 launchd PrivilegedHelperTool 或\n"
            "pkexec-equivalent 授权 helper 执行 (privilege escalation is user-initiated)。\n"
            "本面板不会自动提权，也不会自动重试 (no automatic retry)。"
        )
    return (
        "权限不足 / 写门禁未开 (exit 4): 请在提升权限的管理员 PowerShell 模块宿主中运行\n"
        "(elevated helper, SeSystemEnvironmentPrivilege)。\n"
        "本面板不会自动提权，也不会自动重试 (no automatic retry)。"
    )


def refusal_guidance() -> str:
    """Spec 06 §3.2: exit-3 policy refusal dialog; MUST NOT retry."""
    return (
        "策略拒写 (policy refusal, exit 3): 控制字节为外来 (Foreign) 或目标为保留项 (reserved)。\n"
        "该请求在当前策略下永久无效 —— MUST NOT 自动重试 (do not retry)。"
    )


def report_failure(result: CtlResult) -> None:
    """Map a nonzero ctl exit code to the panel dialog texts (Spec 06 §3.2)."""
    stderr_text = result.stderr.strip()
    if stderr_text:
        print(f"multibootctl: {stderr_text}", file=sys.stderr)
    code = result.exit_code
    if code == EXIT_REFUSED:
        print(refusal_guidance(), file=sys.stderr)
    elif code == EXIT_PRIVILEGE:
        print(privilege_guidance(), file=sys.stderr)
    elif code == EXIT_BACKEND:
        print(f"后端 I/O 失败 (backend I/O, exit 2): {stderr_text or 'backend unreachable'}", file=sys.stderr)
    elif code == EXIT_VERIFY:
        print(REBOOT_FORBIDDEN_NOTICE, file=sys.stderr)
    elif code == EXIT_USAGE:
        print("multibootctl 报告用法/参数错误 (exit 1)；请查看其 usage 输出。", file=sys.stderr)


# ---------------------------------------------------------------------------
# Spec 06 §4: dry-run preflight + read-back verification double contract
# ---------------------------------------------------------------------------

def readback_failures(
    tokens: list[str],
    pre_control: dict[str, Any] | None,
    post_control: dict[str, Any],
) -> list[str]:
    """Compare the fresh read-back `control` object against the user's intent."""
    name = tokens[0]
    target = tokens[1] if len(tokens) > 1 else None
    once = post_control.get("once")
    default = post_control.get("default")
    effective = post_control.get("effective_next")
    checks: list[tuple[bool, str]] = []

    def check(ok: bool, label: str, expected: Any, observed: Any) -> None:
        checks.append((ok, f"{label}: expected {expected!r}, observed {observed!r}"))

    if name == "next":
        check(once == target, "control.once", target, once)
        check(effective == target, "control.effective_next", target, effective)
    elif name == "default":
        check(default == target, "control.default", target, default)
        pre_once = (pre_control or {}).get("once") or "none"
        if pre_once == "none":
            check(effective == target, "control.effective_next", target, effective)
        else:
            # A pending ONCE keeps priority over the new DEFAULT (Spec 04 §2.2).
            check(effective == pre_once, "control.effective_next (pending ONCE wins)", pre_once, effective)
    elif name == "clear-next":
        check(once == "none", "control.once", "none", once)
        check(effective == default, "control.effective_next", default, effective)
    elif name == "reset":
        check(once == "none", "control.once", "none", once)
        pre_default = (pre_control or {}).get("default")
        if isinstance(pre_default, str):
            check(default == pre_default, "control.default (manifest baseline)", pre_default, default)
        check(effective == default, "control.effective_next", default, effective)
    return [message for ok, message in checks if not ok]


def readback_alert(failures: list[str]) -> str:
    lines = ["!! 读回校验不匹配 (read-back verification mismatch):"]
    lines += [f"   - {message}" for message in failures]
    lines.append(REBOOT_FORBIDDEN_NOTICE)
    return "\n".join(lines)


def mutation_preflight(
    ctl: str, opts: CtlOptions, tokens: list[str]
) -> tuple[int, CtlResult, dict[str, Any] | None]:
    """Spec 06 §4.1 (a): --dry-run preflight; exit 0 is required before any write."""
    pre_control: dict[str, Any] | None = None
    if tokens[0] in ("default", "reset"):
        # Intent verification for these needs the pre-write baseline (a read).
        pre = run_ctl(ctl, opts, ["status"])
        if pre.exit_code == EXIT_OK:
            pre_control = control_of(pre)
    dry = run_ctl(ctl, opts, tokens, dry_run=True)
    if dry.exit_code != EXIT_OK:
        report_failure(dry)
        return dry.exit_code, dry, pre_control
    return EXIT_OK, dry, pre_control


def mutation_commit(
    ctl: str,
    opts: CtlOptions,
    tokens: list[str],
    pre_control: dict[str, Any] | None,
) -> tuple[int, CtlResult | None]:
    """Spec 06 §4.1 (b)-(e): real write, exit-code gate, fresh read-back, intent check."""
    write = run_ctl(ctl, opts, tokens)
    if write.exit_code != EXIT_OK:
        report_failure(write)
        return write.exit_code, None
    fresh = run_ctl(ctl, opts, ["status"])
    if fresh.exit_code != EXIT_OK:
        report_failure(fresh)
        return fresh.exit_code, None
    failures = readback_failures(tokens, pre_control, control_of(fresh))
    if failures:
        print(readback_alert(failures), file=sys.stderr)
        return EXIT_VERIFY, fresh
    return EXIT_OK, fresh


# ---------------------------------------------------------------------------
# Panel rendering (interactive mode)
# ---------------------------------------------------------------------------

MENU_HELP = (
    "命令: next <id> | default <id> | clear-next | reset | status | list |\n"
    "      reboot | help | quit (q)"
)


def print_menu_help() -> None:
    print(MENU_HELP)


def print_status(payload: dict[str, Any]) -> None:
    control = payload.get("control", {})
    guard = payload.get("guard", {})
    print(f"backend        = {payload.get('backend', 'unknown')}")
    print(f"default        = {control.get('default')}")
    print(f"once           = {control.get('once')}")
    print(f"effective next = {control.get('effective_next')}")
    print(
        f"guard          = {guard.get('state')} "
        f"(fail_count={guard.get('fail_count')}, rollback={guard.get('using_rollback')})"
    )


def print_entries(payload: dict[str, Any]) -> None:
    entries = payload.get("entries", [])
    if not entries:
        print("(未发现可用条目 / no discovered entries)")
        return
    for idx, entry in enumerate(entries, 1):
        marks: list[str] = []
        if entry.get("running"):
            marks.append("当前运行")
        if entry.get("guarded"):
            marks.append("已纳入守卫")
        if not entry.get("available"):
            marks.append("不可用")
        suffix = f" [{', '.join(marks)}]" if marks else ""
        print(f"  {idx}. {entry.get('id')}  {entry.get('title')}{suffix}")


def confirm(prompt: str) -> bool:
    """Plain stdin y/N confirmation (interactive mode only)."""
    try:
        answer = input(prompt)
    except EOFError:
        return False
    return answer.strip().lower() in ("y", "yes")


def once_pending_hint(pre_control: dict[str, Any] | None, name: str) -> str | None:
    """Mirror Spec 04 §4.1: a pending ONCE outranks a newly set DEFAULT."""
    if name != "default" or not pre_control:
        return None
    if pre_control.get("once") not in (None, "none"):
        return "提示: 已存在挂起的一次性切换 —— 一次性切换将在下次重启优先执行。"
    return None


def reboot_hint() -> str:
    """OS-native restart affordance; the reference TUI never reboots by itself."""
    plat = sys.platform
    if plat == "darwin":
        return (
            "macOS 原生重启: Apple 菜单 > 重新启动，或 sudo /sbin/shutdown -r now "
            "（本面板不自动执行）。"
        )
    if plat.startswith("linux"):
        return "Linux 原生重启: systemctl reboot（经 sudo/polkit 授权；本面板不自动执行）。"
    return "Windows 原生重启: 经提升权限宿主的原生重启 API（本面板不自动执行）。"


# ---------------------------------------------------------------------------
# Command execution shared by all modes
# ---------------------------------------------------------------------------

def emit_script_line(
    mode: str,
    op: str,
    exit_code: int,
    payload: dict[str, Any] | None,
    stage: str | None = None,
    extra: dict[str, Any] | None = None,
) -> None:
    """Machine-checkable compact JSON line for scripted/one-shot modes (Spec 06 §7.2)."""
    if mode != "script":
        return
    record: dict[str, Any] = {"op": op, "ok": exit_code == EXIT_OK, "exit_code": exit_code}
    if payload is not None:
        record["payload"] = payload
    if stage:
        record["stage"] = stage
    if extra:
        record.update(extra)
    print(json.dumps(record, ensure_ascii=False, sort_keys=True))


def execute_command(
    ctl: str,
    opts: CtlOptions,
    tokens: list[str],
    allow_reboot: bool,
    mode: str,
) -> int:
    """Run exactly ONE command per Spec 06 §3/§4 and return the code to surface."""
    name = tokens[0]
    if name in READ_COMMANDS:
        result = run_ctl(ctl, opts, tokens)
        if result.exit_code != EXIT_OK:
            report_failure(result)
        elif mode == "interactive":
            if name == "list":
                print_entries(result.payload or {})
            else:
                print_status(result.payload or {})
        extra: dict[str, Any] | None = None
        if result.payload and isinstance(result.payload.get("control"), dict):
            extra = {"effective_next": result.payload["control"].get("effective_next")}
        emit_script_line(mode, name, result.exit_code, result.payload, extra=extra)
        return result.exit_code
    if name in MUTATION_COMMANDS:
        return execute_mutation(ctl, opts, tokens, mode)
    if name == "reboot":
        return execute_reboot(allow_reboot, mode)
    if name in ("help", "?"):
        print_menu_help()
        emit_script_line(mode, "help", EXIT_OK, None)
        return EXIT_OK
    print(f"startup_disk_tui: 未知命令 {name!r}（输入 help 查看用法）", file=sys.stderr)
    emit_script_line(mode, name, EXIT_USAGE, None)
    return EXIT_USAGE


def execute_mutation(ctl: str, opts: CtlOptions, tokens: list[str], mode: str) -> int:
    """Full double-contract sequence for one mutation (Spec 06 §4.1)."""
    name = tokens[0]
    if name in ("next", "default") and len(tokens) < 2:
        print(f"startup_disk_tui: 命令 {name} 需要 <id> 参数", file=sys.stderr)
        emit_script_line(mode, name, EXIT_USAGE, None)
        return EXIT_USAGE

    rc, dry, pre_control = mutation_preflight(ctl, opts, tokens)
    if rc != EXIT_OK:
        emit_script_line(mode, name, rc, dry.payload, stage="preflight")
        return rc

    if mode == "interactive":
        print("计划变更 (dry-run preview):")
        print(json.dumps(dry.payload, indent=2, ensure_ascii=False))
        hint = once_pending_hint(pre_control, name)
        if hint:
            print(hint)
        if not confirm("确认写入? [y/N] "):
            print("已取消 (cancelled)。")
            emit_script_line(mode, name, EXIT_OK, dry.payload, stage="cancelled")
            return EXIT_OK

    rc, fresh = mutation_commit(ctl, opts, tokens, pre_control)
    extra = {"target": tokens[1] if len(tokens) > 1 else None}
    if fresh is not None:
        extra["effective_next"] = control_of(fresh).get("effective_next")
    if mode == "interactive" and rc == EXIT_OK:
        print(f"写入完成并通过读回校验 (verified): effective_next = {extra.get('effective_next')}")
    payload = fresh.payload if fresh is not None else dry.payload
    emit_script_line(mode, name, rc, payload, stage="commit", extra=extra)
    return rc


def execute_reboot(allow_reboot: bool, mode: str) -> int:
    """Reboot affordance: hint only; scripted mode never reboots (Spec 06 §4.2)."""
    if mode == "interactive":
        if not allow_reboot:
            print("未指定 --allow-reboot：仅展示重启提示，不触发重启。")
        elif not confirm("确认立即重启? [y/N] "):
            print("已取消 (cancelled)。")
            return EXIT_OK
    print(reboot_hint())
    return EXIT_OK


# ---------------------------------------------------------------------------
# Session loops
# ---------------------------------------------------------------------------

def bump_first_failure(first_failure: int, rc: int) -> int:
    """Session exit code = exit code of the first failed operation (or 0)."""
    if first_failure == EXIT_OK and rc != EXIT_OK:
        return rc
    return first_failure


def run_oneshot(ctl: str, opts: CtlOptions, tokens: list[str], allow_reboot: bool) -> int:
    """Positional command(s): execute exactly one command, no prompts, no reboot."""
    return execute_command(ctl, opts, tokens, allow_reboot, "script")


def run_scripted(ctl: str, opts: CtlOptions) -> int:
    """--non-interactive: one command per stdin line; JSON lines on stdout."""
    first_failure = EXIT_OK
    for line in sys.stdin:
        tokens = line.split()
        if not tokens:
            continue
        if tokens[0] in QUIT_COMMANDS:
            emit_script_line("script", "quit", EXIT_OK, None)
            break
        rc = execute_command(ctl, opts, tokens, allow_reboot=False, mode="script")
        first_failure = bump_first_failure(first_failure, rc)
    return first_failure


def run_interactive(ctl: str, opts: CtlOptions, allow_reboot: bool) -> int:
    """Plain line-based menu loop (no curses); confirmations for mutations."""
    print("OpenMultiBoot 启动磁盘辅助面板 (Spec 06 参考 TUI)")
    print("所有控制写入均通过 multibootctl 契约完成；本进程不直接写控制存储。")
    first_failure = EXIT_OK
    initial = run_ctl(ctl, opts, ["status"])
    if initial.exit_code == EXIT_OK:
        print_status(initial.payload or {})
    else:
        report_failure(initial)
        first_failure = bump_first_failure(first_failure, initial.exit_code)
    listing = run_ctl(ctl, opts, ["list"])
    if listing.exit_code == EXIT_OK:
        print_entries(listing.payload or {})
    else:
        report_failure(listing)
        first_failure = bump_first_failure(first_failure, listing.exit_code)

    while True:
        try:
            line = input("OMB> ")
        except EOFError:
            line = "quit"
        tokens = line.split()
        if not tokens:
            continue
        if tokens[0] in QUIT_COMMANDS:
            print("再见 (bye)。")
            return first_failure
        rc = execute_command(ctl, opts, tokens, allow_reboot, "interactive")
        first_failure = bump_first_failure(first_failure, rc)
        if rc != EXIT_OK:
            print(f"[exit {rc}] 本次操作未完成；见上方提示。", file=sys.stderr)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="startup_disk_tui.py",
        description="OpenMultiBoot Spec 06 Startup Disk Companion TUI (zero-dependency reference).",
    )
    parser.add_argument("--multibootctl", help="Path to the Spec 04 multibootctl CLI")
    parser.add_argument("--backend", help="Forward --backend NAME to multibootctl")
    parser.add_argument("--state-file", help="Forward --state-file PATH to multibootctl")
    parser.add_argument(
        "--allow-reboot",
        action="store_true",
        help="Let the interactive panel offer a restart hint after read-back verification",
    )
    parser.add_argument(
        "--non-interactive",
        action="store_true",
        help="Scripted mode: commands from stdin, compact JSON-line results on stdout",
    )
    parser.add_argument("command", nargs="*", help="Optional one-shot command (e.g. status)")
    args = parser.parse_args(argv)

    ctl = find_multibootctl(args.multibootctl)
    opts = CtlOptions(backend=args.backend, state_file=args.state_file)
    try:
        if args.command:
            return run_oneshot(ctl, opts, args.command, args.allow_reboot)
        if args.non_interactive:
            return run_scripted(ctl, opts)
        return run_interactive(ctl, opts, args.allow_reboot)
    except TuiError as exc:
        print(f"startup_disk_tui: {exc}", file=sys.stderr)
        return exc.exit_code


if __name__ == "__main__":
    raise SystemExit(main())
