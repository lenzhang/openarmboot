// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Full JSON round-trip tests against the REAL compiled `build/multibootctl`
// on a temporary OMBCv1 (64-byte) state file. Covers the Spec 06 §4.1 double
// contract, read-back verification, refusal mapping for corrupt blocks,
// dry-run purity and exit-code mapping.

import XCTest
import OpenMultiBootClient

final class EspFileBackendTests: XCTestCase {
    private var directory: URL!

    override func setUpWithError() throws {
        try super.setUpWithError()
        guard CLIFixture.binaryURL != nil else {
            throw XCTSkip(CLIFixture.missingBinaryMessage)
        }
        directory = try CLIFixture.makeTemporaryDirectory()
    }

    override func tearDown() {
        if let directory {
            CLIFixture.cleanup(directory)
        }
        super.tearDown()
    }

    /// Decoding of a fresh `status` on the factory baseline: `reset` once
    /// materializes the 64-byte OMBCv1 file; the block decodes clean.
    func testFreshStatusDecodesFactoryBaseline() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let status = try controller.status()
        XCTAssertEqual(status.schemaVersion, 1)
        XCTAssertEqual(status.backend, "esp-file")
        XCTAssertEqual(status.dryRun, false)
        XCTAssertTrue(status.control.owned)
        XCTAssertNotNil(status.control.generation)
        XCTAssertEqual(status.control.defaultID, "manifest-default")
        XCTAssertEqual(status.control.once, "none")
        XCTAssertEqual(status.control.effectiveNext, "manifest-default")
        XCTAssertTrue(status.healthGuard.owned)
        XCTAssertEqual(status.healthGuard.state, "clean")
        XCTAssertEqual(status.healthGuard.failCount, 0)
        XCTAssertEqual(status.healthGuard.maxFails, 2)
        XCTAssertFalse(status.healthGuard.usingRollback)
        XCTAssertFalse(status.healthGuard.lastFailed)
    }

    /// `default ubuntu` followed by a fresh `status` read-back must show
    /// `control.default == "ubuntu"` and `control.effective_next == "ubuntu"`.
    func testSetDefaultUbuntuReadBackVerifies() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let outcome = try controller.setDefault(id: "ubuntu")
        XCTAssertEqual(outcome.readBack.control.defaultID, "ubuntu")
        XCTAssertEqual(outcome.readBack.control.effectiveNext, "ubuntu")
        XCTAssertEqual(outcome.expectedEffectiveNext, "ubuntu")
        // Independent fresh read agrees with the verified read-back.
        let fresh = try controller.status()
        XCTAssertEqual(fresh.control.defaultID, "ubuntu")
        XCTAssertEqual(fresh.control.effectiveNext, "ubuntu")
        // The preflight really ran with --dry-run and exited 0.
        XCTAssertTrue(outcome.preflight.argv.contains("--dry-run"))
        XCTAssertEqual(outcome.preflight.exitCode, 0)
        XCTAssertEqual(outcome.write.exitCode, 0)
    }

    /// `next macos` sets the one-shot ONCE and the read-back must show
    /// `control.effective_next == "macos"` (reboot-once semantics).
    func testSetNextMacosSetsOneShotEffectiveNext() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let outcome = try controller.setNext(id: "macos")
        XCTAssertEqual(outcome.readBack.control.once, "macos")
        XCTAssertEqual(outcome.readBack.control.effectiveNext, "macos")
        // ONCE does not clobber the persistent DEFAULT.
        XCTAssertEqual(outcome.readBack.control.defaultID, "manifest-default")
    }

    /// CLI-guaranteed one-shot semantics: a later `default` write PRESERVES
    /// the pending ONCE and ONCE keeps priority for the next boot (Spec 04 §2.2).
    func testOneShotSurvivesLaterDefaultWrite() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        _ = try controller.setNext(id: "macos")
        let outcome = try controller.setDefault(id: "ubuntu")
        let fresh = try controller.status()
        XCTAssertEqual(fresh.control.once, "macos", "pending ONCE must be preserved")
        XCTAssertEqual(fresh.control.effectiveNext, "macos", "pending ONCE must win over DEFAULT")
        XCTAssertEqual(fresh.control.defaultID, "ubuntu")
        // Spec 06 §5.1: the outcome must surface the "one-shot wins" hint.
        XCTAssertNotNil(outcome.pendingOnceHint)
    }

    /// `clear-next` drops the pending ONCE and keeps DEFAULT.
    func testClearNextDropsPendingOnceKeepsDefault() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        _ = try controller.setDefault(id: "ubuntu")
        _ = try controller.setNext(id: "android")
        let outcome = try controller.clearNext()
        let fresh = try controller.status()
        XCTAssertEqual(fresh.control.once, "none")
        XCTAssertEqual(fresh.control.effectiveNext, "ubuntu", "DEFAULT must be kept")
        XCTAssertEqual(outcome.readBack.control.once, "none")
    }

    /// `reset` restores the factory baseline: ONCE cleared, DEFAULT back to
    /// the OMBCv1 baseline label, effective_next consistent with the baseline.
    func testResetRestoresFactoryBaseline() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        _ = try controller.setDefault(id: "ubuntu")
        _ = try controller.setNext(id: "macos")
        let outcome = try controller.reset()
        let fresh = try controller.status()
        XCTAssertEqual(fresh.control.once, "none")
        XCTAssertEqual(fresh.control.defaultID, "manifest-default")
        XCTAssertEqual(fresh.control.effectiveNext, fresh.control.defaultID)
        XCTAssertEqual(outcome.readBack.control.once, "none")
    }

    /// A `--dry-run` invocation must not mutate the state file: the status
    /// observed before and after the dry-run is identical.
    func testDryRunDoesNotMutateState() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        _ = try controller.setDefault(id: "ubuntu")
        let before = try controller.status()
        let preflight = try controller.run(command: ["next", "macos"], dryRun: true)
        XCTAssertEqual(preflight.exitCode, 0)
        let after = try controller.status()
        XCTAssertEqual(before, after, "dry-run must not mutate the OMBCv1 block")
    }

    /// The preflight preview shows the exact argv and the computed after
    /// state (Spec 06 §4.1(a)); `dry_run` is reported true in its JSON.
    func testPreflightShowsArgvAndDryRunJSON() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let preflight = try controller.preflight(command: ["next", "ubuntu"])
        XCTAssertTrue(preflight.argv.contains("--json"))
        XCTAssertTrue(preflight.argv.contains("--dry-run"))
        XCTAssertTrue(preflight.argv.contains("esp-file"))
        XCTAssertTrue(preflight.argv.contains("ubuntu"))
        XCTAssertTrue(preflight.jsonText.contains("\"dry_run\": true"))
        XCTAssertTrue(preflight.jsonText.contains("\"once\": \"ubuntu\""))
        // Dry-run previewed the target without writing it.
        let fresh = try controller.status()
        XCTAssertEqual(fresh.control.once, "none")
    }

    /// A corrupted OMBCv1 block (non-zero bytes, invalid CRC) is a policy
    /// refusal: the CLI exits 3 and the client throws `.refused`.
    func testCorruptStateFileThrowsRefused() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let stateFile = directory.appendingPathComponent("ombc-v1.bin")
        try Data(count: 64).write(to: stateFile)  // valid zero baseline first
        let garbage = Data(repeating: 0xAB, count: 64)  // non-zero, invalid magic/CRC
        try garbage.write(to: stateFile)
        // JSON mode: the error object goes to stdout, stderr stays empty, so
        // the mapped `.refused` carries an empty detail.
        CLIFixture.expectError(.refused(detail: "")) {
            _ = try controller.status()
        }
    }

    /// The corrupt block also blocks mutations: the `--dry-run` preflight
    /// (exit 3) gates the sequence BEFORE any write is attempted, so the
    /// garbage bytes stay untouched (Spec 06 §4.1(a), no auto-retry).
    func testCorruptStateFileBlocksMutationBeforeWrite() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        let stateFile = directory.appendingPathComponent("ombc-v1.bin")
        let garbage = Data(repeating: 0xAB, count: 64)
        try garbage.write(to: stateFile)
        do {
            _ = try controller.setNext(id: "macos")
            XCTFail("preflight refusal must abort the mutation")
        } catch let error as MultibootError {
            guard case .refused = error else {
                XCTFail("expected .refused, got \(error)")
                return
            }
        }
        let observed = try Data(contentsOf: stateFile)
        XCTAssertEqual(observed, garbage, "no write may happen after a failed preflight")
    }

    /// Missing target argument is a usage error (exit 1) mapped to `.usage`.
    func testMissingTargetMapsToUsage() throws {
        let controller = try CLIFixture.espFileController(directory: directory)
        do {
            _ = try controller.run(command: ["next"])
            XCTFail("expected .usage for missing target")
        } catch let error as MultibootError {
            guard case .usage = error else {
                XCTFail("expected .usage, got \(error)")
                return
            }
        }
    }

    /// Spec 04 §2.3 exit codes 1..5 map to exactly one typed error case each;
    /// exit 0 is success and maps to no error.
    func testExitCodeMappingCoversAllCodes() {
        XCTAssertNil(MultibootError(exitCode: 0, detail: "ok"))
        XCTAssertEqual(MultibootError(exitCode: 1, detail: "usage"), .usage(detail: "usage"))
        XCTAssertEqual(MultibootError(exitCode: 2, detail: "io"), .backendIO(detail: "io"))
        XCTAssertEqual(MultibootError(exitCode: 3, detail: "refused"), .refused(detail: "refused"))
        XCTAssertEqual(MultibootError(exitCode: 4, detail: "perm"), .permission(detail: "perm"))
        if case .verificationMismatch = MultibootError(exitCode: 5, detail: "mismatch") {} else {
            XCTFail("exit 5 must map to .verificationMismatch")
        }
        if case .cliDefect = MultibootError(exitCode: 7, detail: "weird") {} else {
            XCTFail("unknown exit code must map to .cliDefect")
        }
    }

    /// The companion never reboots: it exposes a static restart hint that
    /// points at the OS-native path and states it does not reboot itself.
    func testRestartHintIsStaticAndNonRebooting() {
        let hint = MultibootController.restartHint
        XCTAssertFalse(hint.isEmpty)
        XCTAssertTrue(hint.contains("shutdown -r now"))
        XCTAssertTrue(hint.lowercased().contains("never invokes reboot"))
    }

    /// The binary resolver finds the repo-root `build/multibootctl` relative
    /// to the package directory (no hardcoded absolute paths).
    func testBinaryResolverFindsRepoBuildBinary() throws {
        guard let url = MultibootController.resolveBinaryURL() else {
            throw XCTSkip(CLIFixture.missingBinaryMessage)
        }
        XCTAssertTrue(FileManager.default.isExecutableFile(atPath: url.path))
        XCTAssertTrue(url.path.hasSuffix("build/multibootctl"))
    }
}

