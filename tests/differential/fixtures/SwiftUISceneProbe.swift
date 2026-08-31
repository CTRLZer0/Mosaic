/*
 * Mosaic — SwiftUI differential ABI fixture.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This source is compiled on macOS only to observe the real SwiftUI symbols
 * selected by the installed Apple SDK. It is not itself a compatibility shim.
 */

import SwiftUI

@main
struct MosaicSwiftUISceneProbe: App {
    var body: some Scene {
        WindowGroup("Primary", id: "primary") {
            VStack {
                Text("Mosaic SwiftUI Probe")
                Button("Probe") {}
            }
            .frame(minWidth: 480, minHeight: 320)
        }

        Window("Inspector", id: "inspector") {
            Text("Inspector")
                .frame(minWidth: 320, minHeight: 220)
        }

        Settings {
            Form {
                Text("Settings")
            }
            .frame(width: 420, height: 280)
        }
    }
}
