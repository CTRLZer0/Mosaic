/*
 * Mosaic — SwiftUI lifecycle bridge for isolated AOT runners.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: same-process C ABI handoff consumed by the MSUI facade when the
 * guest reaches SwiftUI.App.main. The transport/session identity remains the
 * existing generation-bound runner environment and stdout supervision path.
 * Changelog:
 * - 2026-08-30: use unbuffered fd writes for Swift 6 concurrency safety.
 * - 2026-08-30: initial App.main bridge with transparent host fallback.
 */

import Darwin
import Foundation

/// ABI result consumed by MosaicSwiftUICompat:
///   > 0  lifecycle fully handled by Mosaic; do not enter host App.main
///   = 0  bridge observed the bootstrap but host SwiftUI remains authoritative
///   < 0  bridge rejected the request; facade may fail closed or fall back
@_cdecl("MosaicRunnerHandleSwiftUIAppMainV1")
public func MosaicRunnerHandleSwiftUIAppMainV1(
    _ appMetadata: UnsafeRawPointer?,
    _ appWitnessTable: UnsafeRawPointer?,
    _ swiftContext: UnsafeRawPointer?
) -> Int32 {
    let environment = ProcessInfo.processInfo.environment
    guard environment["MOSAIC_SWIFTUI_COMPAT_ACTIVE"] == "1" else {
        return -1
    }

    let frameKey = environment["MOSAIC_GUEST_FRAME_KEY"] ?? ""
    let slot = environment["MOSAIC_RUNNER_SLOT"] ?? "?"
    let generation = environment["MOSAIC_RUNNER_GENERATION"] ?? "?"
    guard !frameKey.isEmpty else {
        let error = "[MosaicSwiftUI] runner lifecycle bridge rejected App.main: missing frame key\n"
        error.withCString { bytes in
            _ = write(STDERR_FILENO, bytes, strlen(bytes))
        }
        return -1
    }

    setenv("MOSAIC_SWIFTUI_LIFECYCLE_BRIDGE", "runner-v1", 1)

    // Never log metadata/witness addresses: they are process-private ABI state
    // and provide no useful cross-process identity. Presence is enough for the
    // compatibility diagnostic and avoids leaking ASLR information.
    let metadata = appMetadata != nil ? "yes" : "no"
    let witness = appWitnessTable != nil ? "yes" : "no"
    let actor = swiftContext != nil ? "yes" : "no"
    let diagnostic = "[MosaicSwiftUI] App.main bridge runner=Slot\(slot)/g\(generation) " +
        "frame=\(frameKey) metadata=\(metadata) witness=\(witness) swiftself=\(actor) " +
        "ownership=host-fallback\n"
    diagnostic.withCString { bytes in
        _ = write(STDERR_FILENO, bytes, strlen(bytes))
    }

    // Scene graph extraction/hosting has not taken ownership yet. Returning 0
    // keeps the interposer transparent while preserving this stable callback
    // ABI for the managed lifecycle implementation.
    return 0
}
