/*
 * Mosaic — SwiftUI guest App type introspection.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: re-enters Swift's generic type system from the App.main interposer
 * without decoding protocol witness tables or instantiating the guest App.
 * Changelog:
 * - 2026-08-31: initial side-effect-free App/Body metadata introspection.
 */

import Darwin
import Foundation
import SwiftUI

private let mosaicSwiftUIControlPrefix = "__MOSAIC_UI__"
private let mosaicSwiftUIMaximumAppTypeBytes = 4 * 1024
private let mosaicSwiftUIMaximumBodyTypeBytes = 32 * 1024

private func mosaicSwiftUISafeFrameKey(_ value: String) -> Bool {
    guard !value.isEmpty, value.utf8.count <= 512 else { return false }
    return value.utf8.allSatisfy { byte in
        switch byte {
        case 45, 46, 48...57, 65...90, 95, 97...122:
            return true
        default:
            return false
        }
    }
}

private func mosaicSwiftUIWriteAll(_ data: Data, fd: Int32) -> Bool {
    data.withUnsafeBytes { rawBuffer in
        guard var cursor = rawBuffer.baseAddress else { return data.isEmpty }
        var remaining = rawBuffer.count
        while remaining > 0 {
            let written = write(fd, cursor, remaining)
            if written < 0 {
                if errno == EINTR { continue }
                return false
            }
            if written == 0 { return false }
            remaining -= written
            cursor = cursor.advanced(by: written)
        }
        return true
    }
}

private func mosaicSwiftUIPublishTypeObservation(
    frameKey: String,
    appType: String,
    bodyType: String
) -> Bool {
    let payload: [String: Any] = [
        "schema": 1,
        "kind": "swiftui-app-type",
        "frameKey": frameKey,
        "bridge": "msui-generic-app-v1",
        "ownership": "inspection-only",
        "appType": appType,
        "bodyType": bodyType,
    ]
    guard JSONSerialization.isValidJSONObject(payload),
          let encoded = try? JSONSerialization.data(withJSONObject: payload, options: [.sortedKeys])
    else {
        return false
    }

    var line = Data(mosaicSwiftUIControlPrefix.utf8)
    line.append(encoded)
    line.append(0x0A)
    return mosaicSwiftUIWriteAll(line, fd: STDOUT_FILENO)
}

/// Fixed-name Swift calling-convention entry point consumed by the Objective-C
/// App.main interposer. For a generic `A: App` function Swift passes the explicit
/// metatype plus hidden `A` metadata and `A: App` witness table. The interposer
/// already receives exactly those values from SwiftUI.App.main, so forwarding
/// them here lets the compiler resolve `A.Body` without any witness-table offset
/// assumptions.
///
/// This function intentionally never evaluates `A.init()` or `A.body`; fallback
/// to native SwiftUI must instantiate the application exactly once.
@_silgen_name("MosaicSwiftUIInspectAppTypeV1")
@MainActor
public func mosaicSwiftUIInspectAppTypeV1<A: SwiftUI.App>(_ appType: A.Type) -> Int32 {
    _ = appType

    let environment = ProcessInfo.processInfo.environment
    guard let frameKey = environment["MOSAIC_GUEST_FRAME_KEY"],
          mosaicSwiftUISafeFrameKey(frameKey)
    else {
        return -1
    }

    let appName = String(reflecting: A.self)
    let bodyName = String(reflecting: A.Body.self)
    guard appName.utf8.count <= mosaicSwiftUIMaximumAppTypeBytes,
          bodyName.utf8.count <= mosaicSwiftUIMaximumBodyTypeBytes
    else {
        return -2
    }

    return mosaicSwiftUIPublishTypeObservation(
        frameKey: frameKey,
        appType: appName,
        bodyType: bodyName
    ) ? 1 : -3
}
