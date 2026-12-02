#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""
OpenMultiBoot v1.0 Manifest Validator (Spec 01).

Validates a `multiboot.toml` (or backward-compatible `unixnu.toml`) manifest against:
  1. File limits (UTF-8, <= 65,536 bytes, valid TOML v1.0 syntax).
  2. `schema/multiboot.v1.schema.json` (zero-dependency built-in JSON Schema validator).
  3. OpenMultiBoot v1.0 semantic invariants (unique IDs, valid boot.default, path safety,
     control backend consistency, rollback & anti-bootloop guard constraints).
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

MAX_MANIFEST_BYTES = 65_536
DEFAULT_SCHEMA_PATH = Path(__file__).resolve().parent.parent / "schema" / "multiboot.v1.schema.json"
PATH_FIELDS = ("path", "initrd", "dtb", "adt", "trustcache")


@dataclass
class ValidationResult:
    valid: bool
    manifest_path: str
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    entry_count: int = 0
    default_entry: str | None = None
    backend: str = "uefi-nvram"
    conformance_hints: list[str] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "schema_version": 1,
            "valid": self.valid,
            "manifest_path": self.manifest_path,
            "entry_count": self.entry_count,
            "default_entry": self.default_entry,
            "backend": self.backend,
            "errors": self.errors,
            "warnings": self.warnings,
            "conformance_hints": self.conformance_hints,
        }


def _check_type(value: Any, expected: str) -> bool:
    if expected == "object":
        return isinstance(value, dict)
    if expected == "array":
        return isinstance(value, list)
    if expected == "string":
        return isinstance(value, str)
    if expected == "boolean":
        return isinstance(value, bool)
    if expected == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if expected == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    return True


def validate_against_schema(instance: Any, schema: dict[str, Any], path: str = "$") -> list[str]:
    """Zero-dependency Draft 2020-12 subset validator covering multiboot.v1.schema.json."""
    errors: list[str] = []

    expected_type = schema.get("type")
    if expected_type is not None and not _check_type(instance, expected_type):
        errors.append(f"{path}: expected type '{expected_type}', got '{type(instance).__name__}'")
        return errors

    if "const" in schema and instance != schema["const"]:
        errors.append(f"{path}: expected constant {schema['const']!r}, got {instance!r}")

    if "enum" in schema and instance not in schema["enum"]:
        errors.append(f"{path}: value {instance!r} not in allowed enum {schema['enum']!r}")

    if isinstance(instance, str):
        if "minLength" in schema and len(instance) < schema["minLength"]:
            errors.append(f"{path}: string shorter than minLength {schema['minLength']}")
        if "maxLength" in schema and len(instance) > schema["maxLength"]:
            errors.append(f"{path}: string longer than maxLength {schema['maxLength']}")
        if "pattern" in schema and re.fullmatch(schema["pattern"], instance) is None:
            errors.append(f"{path}: value {instance!r} does not match pattern {schema['pattern']!r}")

    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < schema["minimum"]:
            errors.append(f"{path}: value {instance} < minimum {schema['minimum']}")
        if "maximum" in schema and instance > schema["maximum"]:
            errors.append(f"{path}: value {instance} > maximum {schema['maximum']}")

    if isinstance(instance, dict):
        for req_key in schema.get("required", []):
            if req_key not in instance:
                errors.append(f"{path}: missing required key '{req_key}'")
        props = schema.get("properties", {})
        if schema.get("additionalProperties") is False:
            for key in instance:
                if key not in props:
                    errors.append(f"{path}: unknown property '{key}'")
        for key, val in instance.items():
            if key in props:
                errors.extend(validate_against_schema(val, props[key], f"{path}.{key}"))

    if isinstance(instance, list):
        if "minItems" in schema and len(instance) < schema["minItems"]:
            errors.append(f"{path}: array has {len(instance)} items, minItems is {schema['minItems']}")
        if "maxItems" in schema and len(instance) > schema["maxItems"]:
            errors.append(f"{path}: array has {len(instance)} items, maxItems is {schema['maxItems']}")
        item_schema = schema.get("items")
        if isinstance(item_schema, dict):
            for idx, item in enumerate(instance):
                errors.extend(validate_against_schema(item, item_schema, f"{path}[{idx}]"))

    return errors


def _validate_safe_esp_path(raw_path: str, field_name: str, errors: list[str]) -> None:
    if "\x00" in raw_path:
        errors.append(f"{field_name}: path contains NUL byte")
        return
    normalized = raw_path.replace("\\", "/")
    parts = [p for p in normalized.split("/") if p != ""]
    if not parts:
        errors.append(f"{field_name}: path {raw_path!r} resolves to empty path")
        return
    if any(p in (".", "..") for p in parts):
        errors.append(f"{field_name}: path {raw_path!r} contains disallowed traversal segment")
    if re.match(r"^[A-Za-z]:", normalized):
        errors.append(f"{field_name}: path {raw_path!r} MUST be ESP-relative without drive letter")


def validate_manifest_dict(
    data: dict[str, Any],
    schema: dict[str, Any],
    manifest_label: str = "<memory>",
) -> ValidationResult:
    errors = validate_against_schema(data, schema)
    warnings: list[str] = []
    hints: list[str] = []

    boot = data.get("boot") if isinstance(data.get("boot"), dict) else {}
    control = data.get("control") if isinstance(data.get("control"), dict) else {}
    entries = data.get("entry") if isinstance(data.get("entry"), list) else []

    backend = control.get("backend", "uefi-nvram") if isinstance(control.get("backend"), str) else "uefi-nvram"
    default_id = boot.get("default") if isinstance(boot.get("default"), str) else None

    # Boot guard timeout invariant: 0 (disabled) or >= 60 s.
    guard_timeout = boot.get("guard_timeout_sec", 180)
    if isinstance(guard_timeout, int) and not isinstance(guard_timeout, bool):
        if 0 < guard_timeout < 60:
            errors.append(
                f"$.boot.guard_timeout_sec: value {guard_timeout} is invalid; MUST be 0 or >= 60 seconds"
            )

    # Timeout hint if > 9 in graphical picker.
    timeout = boot.get("timeout")
    picker_mode = boot.get("picker_mode", "graphical")
    if isinstance(timeout, int) and not isinstance(timeout, bool) and timeout > 9 and picker_mode == "graphical":
        warnings.append(
            f"$.boot.timeout={timeout} exceeds graphical picker single-digit display cap (9 s); firmware will clamp visible countdown to 9."
        )

    # Control backend invariants.
    if backend == "sdam-v2":
        for req_k in ("sdam_ppid", "flag_offset", "guard_offset"):
            if req_k not in control:
                errors.append(f"$.control.{req_k}: required when control.backend == 'sdam-v2'")
        if (
            "flag_offset" in control
            and "guard_offset" in control
            and control["flag_offset"] == control["guard_offset"]
        ):
            errors.append("$.control: flag_offset and guard_offset MUST NOT refer to the same byte")
    elif backend == "esp-file":
        esp_ctrl = control.get("esp_control_path")
        if not isinstance(esp_ctrl, str) or not esp_ctrl:
            errors.append("$.control.esp_control_path: required when control.backend == 'esp-file'")
        else:
            _validate_safe_esp_path(esp_ctrl, "$.control.esp_control_path", errors)

    # Entry index & semantic invariants.
    by_id: dict[str, dict[str, Any]] = {}
    for idx, entry in enumerate(entries):
        if not isinstance(entry, dict):
            continue
        eid = entry.get("id")
        if isinstance(eid, str):
            if eid in by_id:
                errors.append(f"$.entry[{idx}].id: duplicate entry id '{eid}'")
            else:
                by_id[eid] = entry

        etype = entry.get("type")
        role = entry.get("role", "primary")
        guard_mode = entry.get("guard", "auto")
        persistent = entry.get("persistent", False)
        has_path = "path" in entry
        has_action = "action" in entry

        if etype in ("xnu", "linux", "efi"):
            if not has_path:
                errors.append(f"$.entry[{idx}] ({eid}): type '{etype}' requires non-empty 'path'")
            if has_action:
                errors.append(f"$.entry[{idx}] ({eid}): type '{etype}' MUST NOT specify 'action'")
        elif etype == "action":
            if not has_action:
                errors.append(f"$.entry[{idx}] ({eid}): type 'action' requires 'action'")
            if has_path:
                errors.append(f"$.entry[{idx}] ({eid}): type 'action' MUST NOT specify 'path'")
        elif etype == "windows":
            if has_action:
                errors.append(f"$.entry[{idx}] ({eid}): type 'windows' MUST NOT specify 'action'")
            if guard_mode == "always":
                errors.append(
                    f"$.entry[{idx}] ({eid}): type 'windows' MUST NOT force guard='always' (preserves WinRE semantics)"
                )

        if (role == "maintenance" or etype == "action") and guard_mode == "always":
            errors.append(
                f"$.entry[{idx}] ({eid}): maintenance/action entries MUST NOT set guard='always'"
            )

        if guard_mode == "always" and not persistent:
            errors.append(
                f"$.entry[{idx}] ({eid}): guard='always' requires persistent=true (volatile RAM boots must not arm guard)"
            )

        for pf in PATH_FIELDS:
            if pf in entry and isinstance(entry[pf], str):
                _validate_safe_esp_path(entry[pf], f"$.entry[{idx}].{pf}", errors)

    # Cross-entry checks (default & rollback_id).
    if default_id is not None:
        if default_id not in by_id:
            errors.append(f"$.boot.default: '{default_id}' does not match any entry id")
        else:
            def_entry = by_id[default_id]
            if def_entry.get("enabled", True) is False:
                errors.append(f"$.boot.default: '{default_id}' references a disabled entry")
            if def_entry.get("role", "primary") == "rollback":
                errors.append(f"$.boot.default: '{default_id}' MUST NOT point to a role='rollback' entry")

    for idx, entry in enumerate(entries):
        if not isinstance(entry, dict):
            continue
        eid = entry.get("id")
        rb_id = entry.get("rollback_id")
        if rb_id is not None:
            if rb_id == eid:
                errors.append(f"$.entry[{idx}] ({eid}): rollback_id cannot reference itself")
            elif rb_id not in by_id:
                errors.append(f"$.entry[{idx}] ({eid}): rollback_id '{rb_id}' not found")
            else:
                rb = by_id[rb_id]
                if rb.get("enabled", True) is False:
                    errors.append(f"$.entry[{idx}] ({eid}): rollback_id '{rb_id}' is disabled")
                if rb.get("role", "primary") != "rollback":
                    errors.append(
                        f"$.entry[{idx}] ({eid}): rollback_id '{rb_id}' must have role='rollback'"
                    )
                if rb.get("type") != entry.get("type"):
                    errors.append(
                        f"$.entry[{idx}] ({eid}): rollback_id '{rb_id}' type '{rb.get('type')}' != '{entry.get('type')}'"
                    )

    # Conformance level hints.
    if not errors:
        hints.append("Level 1 (Core): manifest schema and semantic invariants satisfied")
        has_guard = isinstance(guard_timeout, int) and guard_timeout >= 60
        has_rollback = any(isinstance(e, dict) and e.get("role") == "rollback" for e in entries)
        if has_guard and has_rollback:
            hints.append("Level 2 (Guarded): health timeout >= 60s and verified rollback entry declared")
        os_entries = [
            e
            for e in entries
            if isinstance(e, dict)
            and e.get("role", "primary") == "primary"
            and (e.get("type") in ("xnu", "linux", "efi", "windows", "android") or e.get("action") == "android")
        ]
        has_maint = any(isinstance(e, dict) and e.get("role") == "maintenance" for e in entries)
        if has_guard and has_rollback and len(os_entries) >= 3 and has_maint and picker_mode == "graphical":
            hints.append(
                f"Level 3 (Full Multi-OS): graphical picker, {len(os_entries)} primary OS entries, and maintenance OS declared"
            )

    return ValidationResult(
        valid=len(errors) == 0,
        manifest_path=manifest_label,
        errors=errors,
        warnings=warnings,
        entry_count=len(entries),
        default_entry=default_id,
        backend=backend,
        conformance_hints=hints,
    )


def validate_manifest_bytes(
    raw: bytes,
    schema_path: Path = DEFAULT_SCHEMA_PATH,
    manifest_label: str = "<bytes>",
) -> ValidationResult:
    if len(raw) > MAX_MANIFEST_BYTES:
        return ValidationResult(
            valid=False,
            manifest_path=manifest_label,
            errors=[f"manifest size {len(raw)} bytes exceeds 64 KiB limit ({MAX_MANIFEST_BYTES})"],
        )
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        return ValidationResult(
            valid=False,
            manifest_path=manifest_label,
            errors=[f"manifest is not valid UTF-8: {exc}"],
        )
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        return ValidationResult(
            valid=False,
            manifest_path=manifest_label,
            errors=[f"TOML syntax error: {exc}"],
        )
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    return validate_manifest_dict(data, schema, manifest_label=manifest_label)


def validate_manifest_file(
    manifest_path: Path,
    schema_path: Path = DEFAULT_SCHEMA_PATH,
) -> ValidationResult:
    raw = manifest_path.read_bytes()
    return validate_manifest_bytes(raw, schema_path=schema_path, manifest_label=str(manifest_path))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Validate an OpenMultiBoot v1.0 multiboot.toml manifest."
    )
    parser.add_argument("manifest", type=Path, help="Path to multiboot.toml (or unixnu.toml)")
    parser.add_argument(
        "--schema",
        type=Path,
        default=DEFAULT_SCHEMA_PATH,
        help="Path to multiboot.v1.schema.json",
    )
    parser.add_argument("--json", action="store_true", help="Emit structured JSON report")
    args = parser.parse_args(argv)

    if not args.manifest.is_file():
        msg = f"manifest file not found: {args.manifest}"
        if args.json:
            print(json.dumps({"schema_version": 1, "valid": False, "errors": [msg]}, indent=2))
        else:
            print(f"ERROR: {msg}", file=sys.stderr)
        return 1

    res = validate_manifest_file(args.manifest, schema_path=args.schema)
    if args.json:
        print(json.dumps(res.to_dict(), indent=2, ensure_ascii=False))
    else:
        status = "VALID" if res.valid else "INVALID"
        print(
            f"[{status}] {res.manifest_path} "
            f"(entries={res.entry_count}, default={res.default_entry}, backend={res.backend})"
        )
        for hint in res.conformance_hints:
            print(f"  + {hint}")
        for warn in res.warnings:
            print(f"  ! WARNING: {warn}")
        for err in res.errors:
            print(f"  x ERROR: {err}", file=sys.stderr)

    return 0 if res.valid else 1


if __name__ == "__main__":
    raise SystemExit(main())
