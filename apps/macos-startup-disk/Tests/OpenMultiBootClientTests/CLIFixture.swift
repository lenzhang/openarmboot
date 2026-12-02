// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Test fixture for the OpenMultiBoot Swift client: locates the REAL compiled
// `build/multibootctl` at the repository root (computed from `#filePath`,
// never a hardcoded absolute path) and provides deterministic, self-cleaning
// temporary state directories.

import Foundation
import XCTest
import OpenMultiBootClient

enum CLIFixture {
    /// The repo-root `build/multibootctl`, or `nil` when it is missing or not
    /// executable. Tests call `XCTSkip` in that case with a clear message.
    static let binaryURL: URL? = {
        // This file: <repo>/apps/macos-startup-disk/Tests/OpenMultiBootClientTests/CLIFixture.swift
        let testFile = URL(fileURLWithPath: #filePath)
        let repoRoot = testFile
            .deletingLastPathComponent()  // OpenMultiBootClientTests
            .deletingLastPathComponent()  // Tests
            .deletingLastPathComponent()  // macos-startup-disk
            .deletingLastPathComponent()  // apps
            .deletingLastPathComponent()  // repository root
        let candidate = repoRoot
            .appendingPathComponent("build")
            .appendingPathComponent("multibootctl")
        if FileManager.default.isExecutableFile(atPath: candidate.path) {
            return candidate
        }
        return nil
    }()

    /// A unique temporary directory for one test (deterministic, no sleeps).
    static func makeTemporaryDirectory() throws -> URL {
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("omb-swift-tests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        return directory
    }

    /// Remove a test temporary directory; safe to call when absent.
    static func cleanup(_ directory: URL) {
        try? FileManager.default.removeItem(at: directory)
    }

    /// An `esp-file` controller over a fresh 64-byte OMBCv1 state file in the
    /// given directory, initialized to the factory baseline via `reset`
    /// (a fresh zero block is also a valid baseline; the CLI treats a missing
    /// file the same way).
    static func espFileController(directory: URL) throws -> MultibootController {
        guard let binary = CLIFixture.binaryURL else {
            throw XCTSkip(missingBinaryMessage)
        }
        let stateFile = directory.appendingPathComponent("ombc-v1.bin").path
        let controller = MultibootController(
            binaryURL: binary,
            options: MultibootOptions(backend: .espFile, stateFile: stateFile)
        )
        _ = try controller.reset()
        return controller
    }

    /// An `sdam-v2` mock controller with synthetic flag/guard bytes.
    static func sdamController(mockByte: UInt8? = nil, mockGuard: UInt8? = nil) throws -> MultibootController {
        guard let binary = CLIFixture.binaryURL else {
            throw XCTSkip(missingBinaryMessage)
        }
        return MultibootController(
            binaryURL: binary,
            options: MultibootOptions(backend: .sdamV2, mockByte: mockByte, mockGuard: mockGuard)
        )
    }

    static var missingBinaryMessage: String {
        """
        REAL build/multibootctl not found (or not executable) at the repository root. \
        Build the reference CLI first (e.g. `make cli`) and re-run the tests.
        """
    }

    /// Assert a thrown error is the expected typed `MultibootError` case.
    static func expectError(
        _ expected: MultibootError,
        _ body: () throws -> Void,
        file: StaticString = #filePath,
        line: UInt = #line
    ) {
        do {
            try body()
            XCTFail("expected error \(expected) but call succeeded", file: file, line: line)
        } catch let error as MultibootError {
            XCTAssertEqual(error, expected, "wrong typed error", file: file, line: line)
        } catch {
            XCTFail("expected \(expected), got unexpected error \(error)", file: file, line: line)
        }
    }
}
