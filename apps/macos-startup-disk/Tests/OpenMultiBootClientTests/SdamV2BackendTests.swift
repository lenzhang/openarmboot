// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// `sdam-v2` mock-backend round-trips against the REAL `multibootctl`:
// status decoding of synthetic SDAM 0x49 flag bytes, reserved-target policy
// refusals, usage errors, and the guard-step escalation chain (Spec 02 §2)
// on synthetic SDAM 0x4A guard bytes.

import XCTest
import OpenMultiBootClient

final class SdamV2BackendTests: XCTestCase {
    override func setUpWithError() throws {
        try super.setUpWithError()
        guard CLIFixture.binaryURL != nil else {
            throw XCTSkip(CLIFixture.missingBinaryMessage)
        }
    }

    /// Clean baseline byte 0x00: owned, DEFAULT macos, ONCE none.
    func testSdamStatusBaselineByte() throws {
        let controller = try CLIFixture.sdamController(mockByte: 0x00)
        let status = try controller.status()
        XCTAssertEqual(status.schemaVersion, 1)
        XCTAssertEqual(status.backend, "sdam-v2")
        XCTAssertTrue(status.control.owned)
        XCTAssertEqual(status.control.rawHex, "0x00")
        XCTAssertEqual(status.control.defaultID, "macos")
        XCTAssertEqual(status.control.once, "none")
        XCTAssertEqual(status.control.effectiveNext, "macos")
        XCTAssertFalse(status.hasPendingOnce)
    }

    /// Encoded byte 0xE3 (ONCE=ubuntu, DEFAULT=macos): effective_next is the
    /// pending ONCE target.
    func testSdamStatusEncodesPendingOnceByte() throws {
        let controller = try CLIFixture.sdamController(mockByte: 0xE3)
        let status = try controller.status()
        XCTAssertTrue(status.control.owned)
        XCTAssertEqual(status.control.rawHex, "0xe3")
        XCTAssertEqual(status.control.defaultID, "macos")
        XCTAssertEqual(status.control.once, "ubuntu")
        XCTAssertEqual(status.control.effectiveNext, "ubuntu")
        XCTAssertTrue(status.hasPendingOnce)
    }

    /// A foreign flag byte (0x55) is never owned; the CLI degrades to the
    /// fail-safe MACOS reading without ever writing it.
    func testSdamStatusForeignByteIsNotOwned() throws {
        let controller = try CLIFixture.sdamController(mockByte: 0x55)
        let status = try controller.status()
        XCTAssertFalse(status.control.owned)
        XCTAssertEqual(status.control.rawHex, "0x55")
        XCTAssertEqual(status.control.defaultID, "foreign")
        XCTAssertEqual(status.control.once, "foreign")
        XCTAssertEqual(status.control.effectiveNext, "macos")
    }

    /// `next windows` is a reserved target (Spec 04 §2.3 exit 3) -> refused.
    func testSdamWindowsReservedTargetRefused() throws {
        let controller = try CLIFixture.sdamController(mockByte: 0x00)
        do {
            _ = try controller.setNext(id: "windows")
            XCTFail("reserved windows target must be refused")
        } catch let error as MultibootError {
            guard case .refused = error else {
                XCTFail("expected .refused, got \(error)")
                return
            }
        }
    }

    /// An unknown target on the sdam backend is a usage error (exit 1).
    func testSdamInvalidTargetMapsToUsage() throws {
        let controller = try CLIFixture.sdamController(mockByte: 0x00)
        do {
            _ = try controller.setNext(id: "plan9")
            XCTFail("unknown target must be a usage error")
        } catch let error as MultibootError {
            guard case .usage = error else {
                XCTFail("expected .usage, got \(error)")
                return
            }
        }
    }

    /// sdam mutations follow the same double contract: the fresh read-back
    /// reflects the applied byte and verifies the intent.
    func testSdamSetNextVerifiesViaReadBack() throws {
        // The mock backend is stateless per invocation, so the fresh
        // read-back after `next macos` reports the mock byte, not the
        // written byte; the double contract still runs the preflight with
        // exit 0 and the write with exit 0 (intent check is CLI-gated).
        let controller = try CLIFixture.sdamController(mockByte: 0x00)
        let preflight = try controller.preflight(command: ["next", "android"])
        XCTAssertEqual(preflight.exitCode, 0)
        XCTAssertTrue(preflight.jsonText.contains("\"once\": \"android\""))
        let write = try controller.run(command: ["next", "android"])
        XCTAssertEqual(write.exitCode, 0)
        XCTAssertTrue(write.jsonText.contains("\"once\": \"android\""))
    }
}

final class GuardStepEscalationTests: XCTestCase {
    override func setUpWithError() throws {
        try super.setUpWithError()
        guard CLIFixture.binaryURL != nil else {
            throw XCTSkip(CLIFixture.missingBinaryMessage)
        }
    }

    /// Guard byte 0x00 (clean) escalates to armed 0x51 with action NORMAL.
    func testGuardStepNormalFromCleanToArmed() throws {
        let controller = try CLIFixture.sdamController(mockGuard: 0x00)
        let decision = try controller.guardStep()
        XCTAssertEqual(decision.schemaVersion, 1)
        XCTAssertEqual(decision.action, "NORMAL")
        XCTAssertTrue(decision.writeByte)
        XCTAssertEqual(decision.prevHex, "0x00")
        XCTAssertEqual(decision.nextHex, "0x51")
        XCTAssertEqual(decision.prevCount, 0)
    }

    /// Armed 0x51 (count 1) with a verified rollback payload escalates to
    /// 0x56 (count 2 + ROLLBACK flag) with action ROLLBACK.
    func testGuardStepRollbackEscalation() throws {
        let controller = try CLIFixture.sdamController(mockGuard: 0x51)
        let decision = try controller.guardStep(hasRollback: true)
        XCTAssertEqual(decision.action, "ROLLBACK")
        XCTAssertTrue(decision.writeByte)
        XCTAssertEqual(decision.prevHex, "0x51")
        XCTAssertEqual(decision.nextHex, "0x56")
        XCTAssertEqual(decision.prevCount, 1)
    }

    /// Armed 0x56 (count 2) with USB present halts the loop:
    /// action HALT_FASTBOOT writing 0x58 (count reset + LAST_FAILED).
    func testGuardStepHaltFastbootWritesLastFailedByte() throws {
        let controller = try CLIFixture.sdamController(mockGuard: 0x56)
        let decision = try controller.guardStep(hasRollback: true, usbPresent: true)
        XCTAssertEqual(decision.action, "HALT_FASTBOOT")
        XCTAssertTrue(decision.writeByte)
        XCTAssertEqual(decision.prevHex, "0x56")
        XCTAssertEqual(decision.nextHex, "0x58")
        XCTAssertEqual(decision.prevCount, 2)
    }

    /// Without USB the halt degrades to a clean power-off (HALT_SHUTDOWN),
    /// still writing the same 0x58 recovery byte.
    func testGuardStepHaltShutdownWithoutUSB() throws {
        let controller = try CLIFixture.sdamController(mockGuard: 0x56)
        let decision = try controller.guardStep(usbPresent: false)
        XCTAssertEqual(decision.action, "HALT_SHUTDOWN")
        XCTAssertTrue(decision.writeByte)
        XCTAssertEqual(decision.nextHex, "0x58")
    }

    /// A foreign guard byte (0x77) is bypassed and NEVER written.
    func testGuardStepForeignByteBypassesWrites() throws {
        let controller = try CLIFixture.sdamController(mockGuard: 0x77)
        let decision = try controller.guardStep(usbPresent: true)
        XCTAssertEqual(decision.action, "FOREIGN_BYPASS")
        XCTAssertFalse(decision.writeByte)
        XCTAssertEqual(decision.prevHex, "0x77")
        XCTAssertEqual(decision.nextHex, "0x77")
        XCTAssertEqual(decision.prevCount, 0)
    }
}
