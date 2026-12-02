// swift-tools-version: 5.9
// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// OpenMultiBoot Phase 4 — de-branded macOS Startup Disk companion app
// (OpenMultiBoot Spec 06). Zero external package dependencies: the client
// library drives the Spec 04 `multibootctl` contract through a subprocess,
// and the app is plain SwiftUI with SF Symbols only.

import PackageDescription

let package = Package(
    name: "macos-startup-disk",
    platforms: [
        .macOS(.v14)
    ],
    targets: [
        // Typed Spec 04/06 JSON client + `multibootctl` subprocess driver.
        .target(
            name: "OpenMultiBootClient"
        ),
        // SwiftUI Startup Disk panel (macOS 14+, SF Symbols, no assets).
        .executableTarget(
            name: "OpenMultiBootApp",
            dependencies: ["OpenMultiBootClient"]
        ),
        // Round-trip tests against the real compiled `build/multibootctl`.
        .testTarget(
            name: "OpenMultiBootClientTests",
            dependencies: ["OpenMultiBootClient"]
        )
    ]
)
