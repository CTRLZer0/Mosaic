/*
 * Mosaic — SwiftUI lifecycle bridge for isolated AOT runners.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: same-process C ABI handoff consumed by the MSUI facade when the
 * guest reaches SwiftUI App/Scene boundaries. Cross-process delivery remains
 * the existing generation-bound runner stdout/control plane.
 * Changelog:
 * - 2026-08-31: inspect guest App/Body types by opening Swift metadata as an App existential.
 * - 2026-08-30: publish scene create/update/close with stable 64-bit instance ids.
 * - 2026-08-30: keep Swift 6 diagnostics interpolation parse-safe.
 * - 2026-08-30: publish App.main through the existing __MOSAIC_UI__ control plane.
 * - 2026-08-30: use unbuffered fd writes for Swift 6 concurrency safety.
 * - 2026-08-30: initial App.main bridge with transparent host fallback.
 */

import Darwin
import Foundation
import SwiftUI

private let mosaicSwiftUIControlPrefix = "__MOSAIC_UI__"
private let mosaicSwiftUISemanticIDMaximumBytes = 1024
private let mosaicSwiftUITitleMaximumBytes = 4096
private let mosaicSwiftUIAppTypeMaximumBytes = 4 * 1024
private let mosaicSwiftUIBodyTypeMaximumBytes = 32 * 1024
private let mosaicSwiftUICoordinateLimit = 10_000_000.0
private let mosaicSwiftUISceneFlagMask: UInt32 = 0x3

private func mosaicWriteRunnerLine(_ line: String, fd: Int32) {
    line.withCString { bytes in
        _ = write(fd, bytes, strlen(bytes))
    }
}

@discardableResult
private func mosaicPublishSwiftUIControlEvent(_ payload: [String: Any]) -> Bool {
    guard JSONSerialization.isValidJSONObject(payload),
          let data = try? JSONSerialization.data(withJSONObject: payload, options: [.sortedKeys]),
          let json = String(data: data, encoding: .utf8)
    else {
        return false
    }
    mosaicWriteRunnerLine("\(mosaicSwiftUIControlPrefix)\(json)\n", fd: STDOUT_FILENO)
    return true
}

private func mosaicRunnerIdentity() -> (frameKey: String, slot: String, generation: String)? {
    let environment = ProcessInfo.processInfo.environment
    guard environment["MOSAIC_SWIFTUI_COMPAT_ACTIVE"] == "1" else { return nil }
    let frameKey = environment["MOSAIC_GUEST_FRAME_KEY"] ?? ""
    guard !frameKey.isEmpty else { return nil }
    return (
        frameKey,
        environment["MOSAIC_RUNNER_SLOT"] ?? "?",
        environment["MOSAIC_RUNNER_GENERATION"] ?? "?"
    )
}

private func mosaicBoundedCString(
    _ pointer: UnsafePointer<CChar>?,
    maximumBytes: Int,
    allowEmpty: Bool
) -> String? {
    guard let pointer else { return allowEmpty ? "" : nil }
    let length = strnlen(pointer, maximumBytes + 1)
    guard length <= maximumBytes, allowEmpty || length > 0 else { return nil }
    let bytes = UnsafeRawPointer(pointer).assumingMemoryBound(to: UInt8.self)
    return String(bytes: UnsafeBufferPointer(start: bytes, count: length), encoding: .utf8)
}

private func mosaicValidSceneGeometry(
    x: Double,
    y: Double,
    width: Double,
    height: Double
) -> Bool {
    guard x.isFinite, y.isFinite, width.isFinite, height.isFinite,
          width > 0.0, height > 0.0
    else { return false }
    return abs(x) <= mosaicSwiftUICoordinateLimit &&
        abs(y) <= mosaicSwiftUICoordinateLimit &&
        width <= mosaicSwiftUICoordinateLimit &&
        height <= mosaicSwiftUICoordinateLimit
}

private func mosaicSceneKindName(_ kind: UInt32) -> String? {
    switch kind {
    case 0: return "window-group"
    case 1: return "window"
    case 2: return "settings"
    case 3: return "document"
    default: return nil
    }
}

/// Opens the concrete App type from the metadata pointer already supplied to
/// SwiftUI.App.main. The dynamic cast asks the Swift runtime to validate the
/// conformance; `_openExistential` then lets the compiler recover `A.Body`
/// without Mosaic decoding a protocol witness table or instantiating `A`.
///
/// This is observation-only. It never evaluates `A.init()` or `A.body`, so the
/// native App.main fallback remains the sole owner of application construction.
@_cdecl("MosaicRunnerInspectSwiftUIAppTypeV1")
public func MosaicRunnerInspectSwiftUIAppTypeV1(
    _ appMetadata: UnsafeRawPointer?,
    _ appWitnessTable: UnsafeRawPointer?
) -> Int32 {
    guard let appMetadata, appWitnessTable != nil,
          let identity = mosaicRunnerIdentity()
    else {
        return -1
    }

    let runtimeType = unsafeBitCast(appMetadata, to: Any.Type.self)
    guard let appType = runtimeType as? any SwiftUI.App.Type else {
        return -2
    }

    func inspectOpened<A: SwiftUI.App>(_ type: A.Type) -> Int32 {
        _ = type
        let appName = String(reflecting: A.self)
        let bodyName = String(reflecting: A.Body.self)
        guard appName.utf8.count <= mosaicSwiftUIAppTypeMaximumBytes,
              bodyName.utf8.count <= mosaicSwiftUIBodyTypeMaximumBytes
        else {
            return -3
        }

        return mosaicPublishSwiftUIControlEvent([
            "schema": 1,
            "kind": "swiftui-app-type",
            "frameKey": identity.frameKey,
            "slot": identity.slot,
            "generation": identity.generation,
            "bridge": "runner-open-existential-v1",
            "ownership": "inspection-only",
            "appType": appName,
            "bodyType": bodyName,
        ]) ? 1 : -4
    }

    return _openExistential(appType, do: inspectOpened)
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
    guard let identity = mosaicRunnerIdentity() else {
        mosaicWriteRunnerLine(
            "[MosaicSwiftUI] runner lifecycle bridge rejected App.main: missing runner identity\n",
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

    _ = mosaicPublishSwiftUIControlEvent([
        "schema": 1,
        "kind": "swiftui-app-main",
        "frameKey": identity.frameKey,
        "bridge": "runner-v1",
        "ownership": "host-fallback",
        "metadataPresent": metadata,
        "witnessPresent": witness,
        "swiftselfPresent": actor,
        "slot": identity.slot,
        "generation": identity.generation,
    ])

    mosaicWriteRunnerLine(
        "[MosaicSwiftUI] App.main bridge runner=Slot\(identity.slot)/g\(identity.generation) " +
            "frame=\(identity.frameKey) metadata=\(metadataLabel) " +
            "witness=\(witnessLabel) swiftself=\(actorLabel) ownership=host-fallback\n",
        fd: STDERR_FILENO
    )

    // Scene graph extraction/hosting has not taken ownership yet. Returning 0
    // keeps the interposer transparent while preserving this stable callback
    // ABI for the managed lifecycle implementation.
    return 0
}

/// action: 1=create, 2=update, 3=close. The facade validates the same inputs
/// before crossing this ABI, but the runner repeats bounds checks because the
/// symbol is process-visible and guest code must not be trusted to call only
/// through MSUI.
@_cdecl("MosaicRunnerHandleSwiftUISceneV1")
public func MosaicRunnerHandleSwiftUISceneV1(
    _ action: UInt32,
    _ instanceID: UInt64,
    _ kind: UInt32,
    _ flags: UInt32,
    _ semanticIDPointer: UnsafePointer<CChar>?,
    _ titlePointer: UnsafePointer<CChar>?,
    _ x: Double,
    _ y: Double,
    _ width: Double,
    _ height: Double
) -> Int32 {
    guard instanceID != 0, let identity = mosaicRunnerIdentity() else { return 0 }

    switch action {
    case 1:
        guard let kindName = mosaicSceneKindName(kind),
              (flags & ~mosaicSwiftUISceneFlagMask) == 0,
              let semanticID = mosaicBoundedCString(
                semanticIDPointer,
                maximumBytes: mosaicSwiftUISemanticIDMaximumBytes,
                allowEmpty: false
              ),
              let title = mosaicBoundedCString(
                titlePointer,
                maximumBytes: mosaicSwiftUITitleMaximumBytes,
                allowEmpty: true
              ),
              mosaicValidSceneGeometry(x: x, y: y, width: width, height: height)
        else { return 0 }

        return mosaicPublishSwiftUIControlEvent([
            "schema": 1,
            "kind": "swiftui-scene-create",
            "frameKey": identity.frameKey,
            "slot": identity.slot,
            "generation": identity.generation,
            "instanceID": String(instanceID),
            "sceneKind": kindName,
            "semanticID": semanticID,
            "title": title,
            "visible": (flags & 0x1) != 0,
            "focused": (flags & 0x2) != 0,
            "x": x,
            "y": y,
            "width": width,
            "height": height,
        ]) ? 1 : 0

    case 2:
        guard (flags & ~mosaicSwiftUISceneFlagMask) == 0,
              mosaicValidSceneGeometry(x: x, y: y, width: width, height: height)
        else { return 0 }

        return mosaicPublishSwiftUIControlEvent([
            "schema": 1,
            "kind": "swiftui-scene-update",
            "frameKey": identity.frameKey,
            "slot": identity.slot,
            "generation": identity.generation,
            "instanceID": String(instanceID),
            "visible": (flags & 0x1) != 0,
            "focused": (flags & 0x2) != 0,
            "x": x,
            "y": y,
            "width": width,
            "height": height,
        ]) ? 1 : 0

    case 3:
        return mosaicPublishSwiftUIControlEvent([
            "schema": 1,
            "kind": "swiftui-scene-close",
            "frameKey": identity.frameKey,
            "slot": identity.slot,
            "generation": identity.generation,
            "instanceID": String(instanceID),
        ]) ? 1 : 0

    default:
        return 0
    }
}
