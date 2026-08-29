/*
 * Mosaic — experimental ExtensionFoundation terminal process.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: iOS 26 AppExtensionProcess target used only to benchmark a future
 *         terminal process backend. It intentionally exposes a tiny ping ABI.
 */
import Darwin
import ExtensionFoundation
import Foundation

@objc(MosaicTerminalProcessXPC)
private protocol MosaicTerminalProcessXPC {
    func ping(_ nonce: NSNumber, withReply reply: @escaping (NSNumber, NSNumber) -> Void)
}

private final class MosaicTerminalProcessService: NSObject, MosaicTerminalProcessXPC {
    static let shared = MosaicTerminalProcessService()

    func ping(_ nonce: NSNumber, withReply reply: @escaping (NSNumber, NSNumber) -> Void) {
        reply(nonce, NSNumber(value: getpid()))
    }
}

@main
struct MosaicTerminalProcessExtension: AppExtension {
    @AppExtensionPoint.Bind
    var extensionPoint: AppExtensionPoint {
        AppExtensionPoint.Identifier(
            host: "dev.mosaic.Mobile",
            name: "MosaicTerminalProcess"
        )
    }

    var configuration: ConnectionHandler {
        ConnectionHandler(onConnection: { connection in
            connection.exportedInterface = NSXPCInterface(with: MosaicTerminalProcessXPC.self)
            connection.exportedObject = MosaicTerminalProcessService.shared
            connection.resume()
            return true
        })
    }
}
