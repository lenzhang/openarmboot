// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Typed errors mapped from the OpenMultiBoot Spec 04 §2.3 standard exit
// codes (0..5) as consumed by the Spec 06 §3.2 companion behavior table:
//   0 = success (never an error), 1 = usage, 2 = backend I/O, 3 = policy
// refusal, 4 = permission / write gate, 5 = read-back verification mismatch.
// A malformed or schema-invalid JSON payload is a CLI defect handled like a
// usage-class error (Spec 06 §3.3); the panel never guesses semantics.

/// Every Spec 04 exit code that denotes failure maps to exactly one case.
public enum MultibootError: Error, Equatable, CustomStringConvertible {
    /// The `multibootctl` binary could not be located (client-side failure).
    case binaryNotFound(diagnostic: String)
    /// Exit 1: argument error / usage problem (input defect, no retry).
    case usage(detail: String)
    /// Exit 2: backend unreachable or I/O failure (one-shot notice, no retry).
    case backendIO(detail: String)
    /// Exit 3: policy refusal (foreign byte, reserved target, corrupt block).
    case refused(detail: String)
    /// Exit 4: insufficient privilege or kernel write gate closed.
    case permission(detail: String)
    /// Exit 5 (and the Spec 06 §4.1(e) UI-side equivalent): the fresh
    /// read-back does not match the user's intent. Reboot is forbidden until
    /// a fresh consistent `status` is observed.
    case verificationMismatch(expected: String, observed: String)
    /// CLI defect: unparseable JSON, missing/invalid `schema_version`, or an
    /// unexpected exit code outside the 0..5 contract (Spec 06 §3.3).
    case cliDefect(detail: String)

    /// Map a `multibootctl` exit code (Spec 04 §2.3) to a typed error.
    /// Exit code 0 means success and yields `nil`.
    public init?(exitCode: Int32, detail: String) {
        switch exitCode {
        case 0:
            return nil
        case 1:
            self = .usage(detail: detail)
        case 2:
            self = .backendIO(detail: detail)
        case 3:
            self = .refused(detail: detail)
        case 4:
            self = .permission(detail: detail)
        case 5:
            self = .verificationMismatch(expected: "read-back", observed: detail)
        default:
            self = .cliDefect(detail: "unexpected multibootctl exit code \(exitCode): \(detail)")
        }
    }

    /// Spec 06 §3.2 / §2.2 user-facing guidance: refusal and permission
    /// failures are terminal for the current operation and are never retried
    /// or auto-escalated; a verification mismatch forbids reboot until a
    /// fresh consistent `status` is observed.
    public var guidance: String {
        switch self {
        case .binaryNotFound(let diagnostic):
            return "multibootctl not found: \(diagnostic). Pass an explicit path to MultibootController(binaryURL:), set the MULTIBOOTCTL environment variable, or install the CLI."
        case .usage(let detail):
            return "multibootctl reported a usage/argument error (exit 1): \(detail) Treat it as an input defect; do not retry."
        case .backendIO(let detail):
            return "Backend I/O failure (exit 2): \(detail) The control backend is unreachable; this notice is shown once and the operation is not retried."
        case .refused(let detail):
            return "Policy refusal (exit 3): \(detail) The request is permanently invalid under the current policy (foreign byte or reserved target) — do not retry."
        case .permission(let detail):
            return "Insufficient privilege / write gate closed (exit 4): \(detail) Control writes must run through the authorized platform entry (launchd PrivilegedHelperTool or a pkexec-equivalent helper). This panel never auto-escalates and never auto-retries."
        case .verificationMismatch(let expected, let observed):
            return "Read-back verification mismatch: expected \(expected), observed \(observed). Reboot is forbidden (Spec 06 §3.2 exit 5) until a fresh, consistent `status` read-back is obtained."
        case .cliDefect(let detail):
            return "multibootctl JSON/CLI defect (handled as an exit-1 class error): \(detail) The panel does not guess semantics; no write proceeds."
        }
    }

    public var description: String {
        switch self {
        case .binaryNotFound(let diagnostic):
            return "binaryNotFound: \(diagnostic)"
        case .usage(let detail):
            return "usage: \(detail)"
        case .backendIO(let detail):
            return "backendIO: \(detail)"
        case .refused(let detail):
            return "refused: \(detail)"
        case .permission(let detail):
            return "permission: \(detail)"
        case .verificationMismatch(let expected, let observed):
            return "verificationMismatch: expected \(expected), observed \(observed)"
        case .cliDefect(let detail):
            return "cliDefect: \(detail)"
        }
    }
}
