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
 * - 2026-08-30: keep Swift 6 diagnostics interpolation parse-safe.
 * - 2026-08-30: publish App.main through the existing __MOSAIC_UI__ control plane.
 * - 2026-08-30: use unbuffered fd writes for Swift 6 concurrency safety.
 * - 2026-08-30: initial App.main bridge with transparent host fallback.
 */

import Darwin
import Foundation

private let mosaicSwiftUIControlPrefix = "__MOSAIC_UI__"

private func mosaicWriteRunnerLine(_ line: String, fd: Int32) {
    line.withCString { bytes in
        _ = write(fd, bytes, strlen(bytes))
    }
}

private func mosaicPublishSwiftUIControlEvent(_ payload: [String: Any]) {
    guard JSONSerialization.isValidJSONObject(payload),
          let data = try? JSONSerialization.data(withJSONObject: payload, options: [.sortedKeys]),
          let json = String(data: data, encoding: .utf8)
    else {
        return
    }
    mosaicWriteRunnerLine("\(mosaicSwiftUIControlPrefix)\(json)\n", fd: STDOUT_FILENO)
}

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
        mosaicWriteRunnerLine(
            "[MosaicSwiftUI] runner lifecycle bridge rejected App.main: missing frame key\n",
            fd: STDERR_FILENO
        )
        return -1
    }

    setenv("MOSAIC_SWIFTUI_LIFECYCLE_BRIDGE", "runner-v1", 1)

    // Never serialize metadata/witness addresses. Presence is useful for ABI
    // diagnostics; addresses are process-private and would leak ASLR state.
    let metadata = appMetadata != nil
    let witness = appWitnessTable != nil
    let actor = swiftContext != nil
    let metadataLabel = metadata ? "yes" : "no"
    let witnessLabel = witness ? "yes" : "no"
    let actorLabel = actor ? "yes" : "no"

    mosaicPublishSwiftUIControlEvent([
        "schema": 1,
        "kind": "swiftui-app-main",
        "frameKey": frameKey,
        "bridge": "runner-v1",
        "ownership": "host-fallback",
        "metadataPresent": metadata,
        "witnessPresent": witness,
        "swiftselfPresent": actor,
        "slot": slot,
        "generation": generation,
    ])

    mosaicWriteRunnerLine(
        "[MosaicSwiftUI] App.main bridge runner=Slot\(slot)/g\(generation) " +
            "frame=\(frameKey) metadata=\(metadataLabel) " +
            "witness=\(witnessLabel) swiftself=\(actorLabel) ownership=host-fallback\n",
        fd: STDERR_FILENO
    )

    // Scene graph extraction/hosting has not taken ownership yet. Returning 0
    // keeps the interposer transparent while preserving this stable callback
    // ABI for the managed lifecycle implementation.
    return 0
}
