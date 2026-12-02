// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Typed Swift models decoding the `multibootctl --json` payloads of the
// OpenMultiBoot Spec 04 §3 JSON schema as consumed by the Spec 06 Startup
// Disk companion. The CLI pretty-prints its JSON with a 2-space indent, so
// a plain `JSONDecoder` consumes it directly. Unknown extra fields are
// ignored automatically (forward compatibility, Spec 06 §3.3).
//
// The reference CLI emits two status shapes:
//   * `esp-file`  -> control carries `generation`; guard carries `max_fails`
//   * `sdam-v2`   -> control and guard carry `raw_hex`
// Both optional fields are modeled as `Optional` so one model decodes both.

import Foundation

/// The `control` object of a `multibootctl --json status` payload.
public struct MultibootControl: Codable, Equatable {
    /// Whether the control unit holds OpenMultiBoot-owned bytes (`true`)
    /// or a foreign byte the panel must not touch (Spec 02 ownership rule).
    public let owned: Bool
    /// Raw control byte as hex (SDAM backends only; absent for `esp-file`).
    public let rawHex: String?
    /// Control-block generation counter (`esp-file` backend only).
    public let generation: Int?
    /// Persistent default OS id, or `"manifest-default"` on the OMBCv1 baseline.
    public let defaultID: String
    /// Pending one-shot OS id, or `"none"` when nothing is queued.
    public let once: String
    /// The OS the device will boot next (pending ONCE outranks DEFAULT).
    public let effectiveNext: String

    enum CodingKeys: String, CodingKey {
        case owned
        case rawHex = "raw_hex"
        case generation
        case defaultID = "default"
        case once
        case effectiveNext = "effective_next"
    }
}

/// The `guard` object of a `multibootctl --json status` payload
/// (pre-OS anti-bootloop Health Guard, Spec 02 §2).
public struct MultibootGuardState: Codable, Equatable {
    /// Whether the guard cell holds OpenMultiBoot-owned bytes.
    public let owned: Bool
    /// Raw guard byte as hex (SDAM backends only; absent for `esp-file`).
    public let rawHex: String?
    /// Guard state label: `clean`, `armed_primary`, `armed_rollback`,
    /// `last_failed` or `foreign`.
    public let state: String
    /// Consecutive failed boot attempts observed by the guard.
    public let failCount: Int
    /// Failure budget before the loop is halted (`esp-file` backend only).
    public let maxFails: Int?
    /// Whether the guard has armed the verified rollback entry.
    public let usingRollback: Bool
    /// Whether the previous boot attempt failed.
    public let lastFailed: Bool

    enum CodingKeys: String, CodingKey {
        case owned
        case rawHex = "raw_hex"
        case state
        case failCount = "fail_count"
        case maxFails = "max_fails"
        case usingRollback = "using_rollback"
        case lastFailed = "last_failed"
    }
}

/// Full decoded `multibootctl --json status` payload (Spec 04 §3.1).
public struct MultibootStatus: Codable, Equatable {
    /// Schema version; the panel treats anything other than `1` as a CLI
    /// defect (Spec 06 §3.3).
    public let schemaVersion: Int
    /// Backend label reported by the CLI (`esp-file`, `sdam-v2`, `mock`).
    public let backend: String
    /// `true` when the payload was produced by a `--dry-run` invocation.
    public let dryRun: Bool?
    /// Boot control view.
    public let control: MultibootControl
    /// Health guard view (JSON key `guard`; `guard` is a Swift keyword).
    public let healthGuard: MultibootGuardState

    enum CodingKeys: String, CodingKey {
        case schemaVersion = "schema_version"
        case backend
        case dryRun = "dry_run"
        case control
        case healthGuard = "guard"
    }

    /// `true` when a one-shot (ONCE) switch is pending.
    public var hasPendingOnce: Bool {
        control.once != "none" && !control.once.isEmpty
    }
}

/// Decoded `multibootctl --json guard-step` decision payload (Spec 02 §2):
/// the next pre-OS anti-bootloop transition computed from a guard byte.
public struct GuardStepDecision: Codable, Equatable {
    /// Schema version; validated like the status payload.
    public let schemaVersion: Int
    /// Decision label: `NORMAL`, `ROLLBACK`, `HALT_FASTBOOT`,
    /// `HALT_SHUTDOWN` or `FOREIGN_BYPASS`.
    public let action: String
    /// Whether the decision asks for a guard byte write.
    public let writeByte: Bool
    /// Current guard byte as hex.
    public let prevHex: String
    /// Guard byte to write as hex (unchanged when `writeByte` is false).
    public let nextHex: String
    /// Failure count observed in the previous byte.
    public let prevCount: Int

    enum CodingKeys: String, CodingKey {
        case schemaVersion = "schema_version"
        case action
        case writeByte = "write_byte"
        case prevHex = "prev_hex"
        case nextHex = "next_hex"
        case prevCount = "prev_count"
    }
}
