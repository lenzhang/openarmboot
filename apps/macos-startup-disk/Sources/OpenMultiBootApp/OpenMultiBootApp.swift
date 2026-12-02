// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// De-branded macOS Startup Disk companion (OpenMultiBoot Spec 06 §5.1):
// a native SwiftUI panel that drives boot control exclusively through the
// Spec 04 `multibootctl` JSON contract. The panel runs unprivileged and
// never touches the raw control storage or the CLI's `--reboot` flag.

import SwiftUI

@main
struct OpenMultiBootApp: App {
    var body: some Scene {
        WindowGroup("OpenMultiBoot Startup Disk") {
            StartupDiskView()
                .frame(minWidth: 560, idealWidth: 640, minHeight: 460, idealHeight: 540)
        }
        .windowResizability(.contentMinSize)
    }
}
