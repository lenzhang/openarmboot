// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Spec 06 Startup Disk companion driver: invokes the real `multibootctl`
// binary as a subprocess and parses exactly one `--json` object per
// invocation (Spec 04 §2, Spec 06 §3).
//
// Guarantees implemented here (Spec 06 §6.2 conformance checklist):
//   * The panel never writes raw control storage; every mutation goes through
//     the CLI contract.
//   * The exit code is the only authoritative signal (Spec 06 §3.1): non-zero
//     exits map to typed `MultibootError` cases (Spec 04 §2.3 codes 1..5).
//   * Every mutation follows the double contract of Spec 06 §4.1:
//     (a) `--dry-run --json` preflight must exit 0,
//     (b) real write, (c) exit-code gate,
//     (d) fresh `status --json` read-back (never a cached copy),
//     (e) intent check on `control.effective_next` (plus `default`/`once`),
//     throwing `.verificationMismatch` on mismatch.
//   * No reboot/shutdown is ever invoked; `MultibootController.restartHint`
//     provides the OS-native affordance instead (Spec 06 §4.2).

import Foundation

/// Backend selector forwarded to the CLI via `--backend`.
public enum MultibootBackend: String, CaseIterable, Equatable {
    case sdamV2 = "sdam-v2"
    case espFile = "esp-file"
    case mock = "mock"
}

/// Pass-through options forwarded to every `multibootctl` invocation
/// (Spec 06 §3.1: `--backend`, `--state-file`, `--mock-byte`, `--mock-guard`).
public struct MultibootOptions: Equatable {
    /// Backend selector; `nil` lets the CLI use its default (`sdam-v2`).
    public var backend: MultibootBackend?
    /// OMBCv1 64-byte control file path (required by the `esp-file` backend).
    public var stateFile: String?
    /// Synthetic SDAM 0x49 boot-flag byte for the mock backend.
    public var mockByte: UInt8?
    /// Synthetic SDAM 0x4A health-guard byte for the mock backend.
    public var mockGuard: UInt8?

    public init(
        backend: MultibootBackend? = nil,
        stateFile: String? = nil,
        mockByte: UInt8? = nil,
        mockGuard: UInt8? = nil
    ) {
        self.backend = backend
        self.stateFile = stateFile
        self.mockByte = mockByte
        self.mockGuard = mockGuard
    }
}

/// Outcome of one `multibootctl --json` invocation.
public struct ControllerResult: Equatable {
    /// Full argv as executed, with the binary path as argv[0]
    /// (shown verbatim in the dry-run preview sheet, Spec 06 §4.1(a)).
    public let argv: [String]
    /// Authoritative exit code (Spec 06 §3.1).
    public let exitCode: Int32
    /// Raw stdout: exactly one pretty-printed JSON object on success.
    public let stdout: String
    /// Human-readable diagnostics, never machine-parsed (Spec 06 §3.1).
    public let stderr: String

    /// The JSON text for preview rendering.
    public var jsonText: String { stdout }
}

/// Result of one fully verified mutation sequence (Spec 06 §4.1).
public struct MutationOutcome: Equatable {
    /// The mutation command tokens, e.g. `["next", "macos"]`.
    public let command: [String]
    /// The successful `--dry-run` preflight (argv + before/after JSON).
    public let preflight: ControllerResult
    /// The real write invocation (exit code 0).
    public let write: ControllerResult
    /// Fresh `status` read-back that verified the intent.
    public let readBack: MultibootStatus
    /// Pre-write baseline status when the intent check needed one
    /// (`default` / `reset`), `nil` otherwise.
    public let preStatus: MultibootStatus?
    /// The `control.effective_next` value the intent check expected.
    public let expectedEffectiveNext: String

    /// Spec 06 §5.1: when a persistent DEFAULT is set while a one-shot ONCE
    /// is pending, the panel must point out that the one-shot switch wins on
    /// the next reboot.
    public var pendingOnceHint: String? {
        guard command.first == "default", let preStatus, preStatus.hasPendingOnce else {
            return nil
        }
        return "A one-shot switch (\(preStatus.control.once)) is pending and will take priority on the next reboot, before the new default."
    }
}

/// Drives the real `multibootctl` binary through the Spec 04/06 contract.
public final class MultibootController {
    /// OS-native restart affordance. The companion never executes any
    /// reboot/shutdown itself and never uses the CLI's `--reboot` flag.
    public static let restartHint = """
        To restart now, use the macOS-native path: Apple menu > Restart, or run \
        `sudo /sbin/shutdown -r now` in a terminal. This panel never invokes \
        reboot/shutdown itself; the write is already saved and verified.
        """

    /// Absolute URL of the `multibootctl` binary this controller drives.
    public private(set) var binaryURL: URL
    /// Pass-through options for every invocation.
    public var options: MultibootOptions

    /// Resolve the CLI: `MULTIBOOTCTL` env var > repo-relative
    /// `build/multibootctl` (computed from the package directory via
    /// `#filePath`) > `multibootctl` on `PATH`.
    public static func resolveBinaryURL() -> URL? {
        if let envPath = ProcessInfo.processInfo.environment["MULTIBOOTCTL"], !envPath.isEmpty {
            return URL(fileURLWithPath: envPath)
        }
        // `#filePath` is this source file's path at compile time:
        // <repo>/apps/macos-startup-disk/Sources/OpenMultiBootClient/<this file>
        // Walk up five levels to reach the repository root.
        let sourceFile = URL(fileURLWithPath: #filePath)
        let repoRoot = sourceFile
            .deletingLastPathComponent()  // Sources/OpenMultiBootClient
            .deletingLastPathComponent()  // Sources
            .deletingLastPathComponent()  // macos-startup-disk
            .deletingLastPathComponent()  // apps
            .deletingLastPathComponent()  // repository root
        let candidate = repoRoot
            .appendingPathComponent("build")
            .appendingPathComponent("multibootctl")
        if FileManager.default.isExecutableFile(atPath: candidate.path) {
            return candidate
        }
        if let pathVariable = ProcessInfo.processInfo.environment["PATH"] {
            for directory in pathVariable.split(separator: ":") where !directory.isEmpty {
                let probe = URL(fileURLWithPath: String(directory))
                    .appendingPathComponent("multibootctl")
                if FileManager.default.isExecutableFile(atPath: probe.path) {
                    return probe
                }
            }
        }
        return nil
    }

    /// Create a controller resolving the CLI through the standard lookup.
    /// Throws `.binaryNotFound` when no executable can be located.
    public convenience init(options: MultibootOptions = MultibootOptions()) throws {
        guard let url = MultibootController.resolveBinaryURL() else {
            throw MultibootError.binaryNotFound(
                diagnostic: "MULTIBOOTCTL is unset, no build/multibootctl next to the repository, and no multibootctl on PATH"
            )
        }
        self.init(binaryURL: url, options: options)
    }

    /// Create a controller driving an explicit `multibootctl` binary.
    public init(binaryURL: URL, options: MultibootOptions = MultibootOptions()) {
        self.binaryURL = binaryURL
        self.options = options
    }

    // MARK: - Reads

    /// Fresh `status` read (`multibootctl --json status`).
    public func status() throws -> MultibootStatus {
        let result = try run(command: ["status"])
        return try Self.decodeStatus(result)
    }

    /// Pre-OS anti-bootloop decision (`multibootctl --json guard-step`)
    /// with the simulated step inputs forwarded as CLI flags.
    public func guardStep(
        hasRollback: Bool = false,
        usbPresent: Bool = false,
        batteryMillivolts: Int? = nil
    ) throws -> GuardStepDecision {
        var flags: [String] = []
        if hasRollback {
            flags.append("--has-rollback")
        }
        if usbPresent {
            flags.append("--usb")
        }
        if let millivolts = batteryMillivolts {
            flags += ["--battery-mv", String(millivolts)]
        }
        let result = try run(command: ["guard-step"], extraFlags: flags)
        return try Self.decodeGuardStep(result)
    }

    // MARK: - Spec 06 §4.1 double-contract mutations

    /// One-shot "reboot once" request: `next <id>` (ONCE set, DEFAULT kept).
    @discardableResult
    public func setNext(id: String) throws -> MutationOutcome {
        try performMutation(command: ["next", id])
    }

    /// Persistent default request: `default <id>` (existing ONCE preserved).
    @discardableResult
    public func setDefault(id: String) throws -> MutationOutcome {
        try performMutation(command: ["default", id])
    }

    /// Drop the pending one-shot override: `clear-next` (DEFAULT kept).
    @discardableResult
    public func clearNext() throws -> MutationOutcome {
        try performMutation(command: ["clear-next"])
    }

    /// Restore the factory baseline: `reset` (ONCE cleared to baseline).
    @discardableResult
    public func reset() throws -> MutationOutcome {
        try performMutation(command: ["reset"])
    }

    /// Dry-run preflight result for the confirmation/preview sheet
    /// (Spec 06 §4.1(a)): shows the exact argv and computed before/after.
    /// Throws the mapped error when the preflight exits non-zero.
    public func preflight(command: [String]) throws -> ControllerResult {
        try run(command: command, dryRun: true)
    }

    // MARK: - Subprocess plumbing

    /// Invoke the CLI with `--json` always on and the configured pass-through
    /// options; throws the typed error mapped from the exit code on non-zero.
    @discardableResult
    public func run(
        command: [String],
        dryRun: Bool = false,
        extraFlags: [String] = []
    ) throws -> ControllerResult {
        let arguments = buildArguments(command: command, dryRun: dryRun, extraFlags: extraFlags)
        guard FileManager.default.isExecutableFile(atPath: binaryURL.path) else {
            throw MultibootError.binaryNotFound(diagnostic: binaryURL.path)
        }
        let process = Process()
        process.executableURL = binaryURL
        process.arguments = arguments
        let stdoutPipe = Pipe()
        let stderrPipe = Pipe()
        process.standardOutput = stdoutPipe
        process.standardError = stderrPipe
        do {
            try process.run()
        } catch {
            throw MultibootError.backendIO(
                detail: "cannot launch multibootctl at \(binaryURL.path): \(error.localizedDescription)"
            )
        }
        let stdoutData = stdoutPipe.fileHandleForReading.readDataToEndOfFile()
        let stderrData = stderrPipe.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        let result = ControllerResult(
            argv: [binaryURL.path] + arguments,
            exitCode: process.terminationStatus,
            stdout: String(decoding: stdoutData, as: UTF8.self),
            stderr: String(decoding: stderrData, as: UTF8.self)
        )
        if let error = MultibootError(exitCode: result.exitCode, detail: result.stderr) {
            throw error
        }
        return result
    }

    private func buildArguments(
        command: [String],
        dryRun: Bool,
        extraFlags: [String]
    ) -> [String] {
        var arguments: [String] = ["--json"]
        if dryRun {
            arguments.append("--dry-run")
        }
        if let backend = options.backend {
            arguments += ["--backend", backend.rawValue]
        }
        if let stateFile = options.stateFile {
            arguments += ["--state-file", stateFile]
        }
        if let mockByte = options.mockByte {
            arguments += ["--mock-byte", String(format: "0x%02X", mockByte)]
        }
        if let mockGuard = options.mockGuard {
            arguments += ["--mock-guard", String(format: "0x%02X", mockGuard)]
        }
        arguments += extraFlags
        arguments += command
        return arguments
    }

    // MARK: - Mutation sequence

    private func performMutation(command: [String]) throws -> MutationOutcome {
        // The intent check for `default` and `reset` needs the pre-write
        // baseline (a read); it is best-effort like the reference TUI.
        var preStatus: MultibootStatus?
        let name = command.first ?? ""
        if name == "default" || name == "reset" {
            preStatus = try? status()
        }

        // (a) Dry-run preflight MUST exit 0 before any real write.
        let preflight = try run(command: command, dryRun: true)

        // (b) Real write; (c) non-zero exit codes throw the mapped error.
        let write = try run(command: command)

        // (d) Fresh read-back status; no cached status may be reused.
        let fresh = try status()

        // (e) Intent check on control.effective_next (plus default/once).
        let failures = Self.readbackFailures(command: command, preStatus: preStatus, fresh: fresh)
        guard failures.isEmpty else {
            throw MultibootError.verificationMismatch(
                expected: failures.map(\.expected).joined(separator: ", "),
                observed: failures.map(\.observed).joined(separator: ", ")
            )
        }
        let expected = Self.expectedEffectiveNext(command: command, preStatus: preStatus, fresh: fresh)
        return MutationOutcome(
            command: command,
            preflight: preflight,
            write: write,
            readBack: fresh,
            preStatus: preStatus,
            expectedEffectiveNext: expected
        )
    }

    /// Intent-check expectation for `control.effective_next` (Spec 06 §4.1(e)).
    private static func expectedEffectiveNext(
        command: [String],
        preStatus: MultibootStatus?,
        fresh: MultibootStatus
    ) -> String {
        let target = command.count > 1 ? command[1] : ""
        switch command.first ?? "" {
        case "next":
            return target
        case "default":
            // A pending ONCE keeps priority over the new DEFAULT (Spec 04 §2.2).
            if let preStatus, preStatus.hasPendingOnce {
                return preStatus.control.once
            }
            return target
        case "clear-next", "reset":
            return fresh.control.defaultID
        default:
            return fresh.control.effectiveNext
        }
    }

    /// Mirrors the reference TUI read-back checks (tools/startup_disk_tui.py):
    /// every control field the user's intent constrains, verified against the
    /// fresh status.
    private static func readbackFailures(
        command: [String],
        preStatus: MultibootStatus?,
        fresh: MultibootStatus
    ) -> [(label: String, expected: String, observed: String)] {
        var failures: [(label: String, expected: String, observed: String)] = []
        let name = command.first ?? ""
        let target = command.count > 1 ? command[1] : ""
        let once = fresh.control.once
        let defaultID = fresh.control.defaultID
        let effective = fresh.control.effectiveNext

        func check(_ ok: Bool, label: String, expected: String, observed: String) {
            if !ok {
                failures.append((label, expected, observed))
            }
        }

        switch name {
        case "next":
            check(once == target, label: "control.once", expected: target, observed: once)
            check(effective == target, label: "control.effective_next", expected: target, observed: effective)
        case "default":
            check(defaultID == target, label: "control.default", expected: target, observed: defaultID)
            let preOnce = preStatus?.control.once ?? "none"
            if preOnce == "none" {
                check(effective == target, label: "control.effective_next", expected: target, observed: effective)
            } else {
                // Pending ONCE wins over the newly set DEFAULT (Spec 04 §2.2).
                check(
                    effective == preOnce,
                    label: "control.effective_next (pending ONCE wins)",
                    expected: preOnce,
                    observed: effective
                )
            }
        case "clear-next":
            check(once == "none", label: "control.once", expected: "none", observed: once)
            check(effective == defaultID, label: "control.effective_next", expected: defaultID, observed: effective)
        case "reset":
            // The factory baseline is backend-defined (the OMBCv1 baseline
            // decodes as `manifest-default`); verify self-consistency only:
            // the one-shot must be cleared and the next boot must equal the
            // baseline default reported by this same fresh read-back.
            check(once == "none", label: "control.once", expected: "none", observed: once)
            check(effective == defaultID, label: "control.effective_next", expected: defaultID, observed: effective)
        default:
            break
        }
        return failures
    }

    // MARK: - JSON decoding (Spec 06 §3.1, §3.3)

    /// Decode exactly one JSON object with `schema_version == 1`; anything
    /// else is a CLI defect handled as a usage-class error.
    static func decodeStatus(_ result: ControllerResult) throws -> MultibootStatus {
        let data = Data(result.stdout.utf8)
        do {
            let status = try JSONDecoder().decode(MultibootStatus.self, from: data)
            guard status.schemaVersion == 1 else {
                throw MultibootError.cliDefect(
                    detail: "status payload has schema_version \(status.schemaVersion), expected 1"
                )
            }
            return status
        } catch let error as MultibootError {
            throw error
        } catch {
            throw MultibootError.cliDefect(
                detail: "unparseable status JSON (CLI bug): \(error.localizedDescription)"
            )
        }
    }

    /// Decode the `guard-step` decision payload with the same validation.
    static func decodeGuardStep(_ result: ControllerResult) throws -> GuardStepDecision {
        let data = Data(result.stdout.utf8)
        do {
            let decision = try JSONDecoder().decode(GuardStepDecision.self, from: data)
            guard decision.schemaVersion == 1 else {
                throw MultibootError.cliDefect(
                    detail: "guard-step payload has schema_version \(decision.schemaVersion), expected 1"
                )
            }
            return decision
        } catch let error as MultibootError {
            throw error
        } catch {
            throw MultibootError.cliDefect(
                detail: "unparseable guard-step JSON (CLI bug): \(error.localizedDescription)"
            )
        }
    }
}
