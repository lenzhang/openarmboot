// swift-tools-version: 5.9
// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// OpenArmBoot Phase 4 — de-branded macOS Startup Disk companion app
// (OpenArmBoot Spec 06). Zero external package dependencies: the client
// library drives the Spec 04 `armbootctl` contract through a subprocess,
// and the app is plain SwiftUI with SF Symbols only.

import PackageDescription

let package = Package(
    name: "macos-startup-disk",
    platforms: [
        .macOS(.v14)
    ],
    targets: [
        // Typed Spec 04/06 JSON client + `armbootctl` subprocess driver.
        .target(
            name: "OpenArmBootClient"
        ),
        // SwiftUI Startup Disk panel (macOS 14+, SF Symbols, no assets).
        .executableTarget(
            name: "OpenArmBootApp",
            dependencies: ["OpenArmBootClient"]
        ),
        // Round-trip tests against the real compiled `build/armbootctl`.
        .testTarget(
            name: "OpenArmBootClientTests",
            dependencies: ["OpenArmBootClient"]
        )
    ]
)
