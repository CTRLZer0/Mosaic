/*
 * Mosaic — AOT runner shared GPU transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: connects the isolated runner to the anonymous host GPU endpoint and
 * installs the generic C shared-surface callbacks used by graphics providers.
 */
import Foundation
import IOSurface

@objc(MosaicGuestGPUTransportXPC)
private protocol MosaicGuestGPUTransportXPC {
    func bindIOSurface(_ surface: IOSurface,
                       windowID: UInt64,
                       width: UInt32,
                       height: UInt32)
    func presentWindowID(_ windowID: UInt64, generation: UInt32)
}

private typealias MosaicSharedSurfaceBindCallback = @convention(c) (
    UnsafeMutableRawPointer?, UInt64, UnsafeMutableRawPointer?, UInt32, UInt32
) -> Int32
private typealias MosaicSharedSurfacePresentCallback = @convention(c) (
    UnsafeMutableRawPointer?, UInt64, UInt32
) -> Int32

@_silgen_name("MOSAICSharedSurfaceTransportSetCallbacks")
private func MOSAICSharedSurfaceTransportSetCallbacks(
    _ bind: MosaicSharedSurfaceBindCallback?,
    _ present: MosaicSharedSurfacePresentCallback?,
    _ context: UnsafeMutableRawPointer?
)

private final class MosaicRunnerGPUClient: @unchecked Sendable {
    private let lock = NSLock()
    private let connection: NSXPCConnection
    private var connected = true

    init(endpoint: NSXPCListenerEndpoint) {
        connection = NSXPCConnection(listenerEndpoint: endpoint)
        let interface = NSXPCInterface(with: MosaicGuestGPUTransportXPC.self)
        interface.setClasses(
            Set([IOSurface.self]),
            for: #selector(MosaicGuestGPUTransportXPC.bindIOSurface(_:windowID:width:height:)),
            argumentIndex: 0,
            ofReply: false
        )
        connection.remoteObjectInterface = interface
        connection.invalidationHandler = { [weak self] in self?.markDisconnected() }
        connection.interruptionHandler = { [weak self] in self?.markDisconnected() }
        connection.resume()
    }

    private func markDisconnected() {
        lock.lock()
        connected = false
        lock.unlock()
    }

    private func proxy() -> MosaicGuestGPUTransportXPC? {
        lock.lock()
        let available = connected
        lock.unlock()
        guard available else { return nil }
        return connection.remoteObjectProxyWithErrorHandler { [weak self] _ in
            self?.markDisconnected()
        } as? MosaicGuestGPUTransportXPC
    }

    func bind(surface: IOSurface,
              windowID: UInt64,
              width: UInt32,
              height: UInt32) -> Bool {
        guard windowID != 0, width != 0, height != 0, let proxy = proxy() else {
            return false
        }
        proxy.bindIOSurface(surface, windowID: windowID, width: width, height: height)
        return true
    }

    func present(windowID: UInt64, generation: UInt32) -> Bool {
        guard windowID != 0, generation != 0, let proxy = proxy() else { return false }
        proxy.presentWindowID(windowID, generation: generation)
        return true
    }

    func invalidate() {
        lock.lock()
        connected = false
        lock.unlock()
        connection.invalidate()
    }
}

nonisolated(unsafe) private var mosaicRunnerGPUClient: MosaicRunnerGPUClient?

private let mosaicRunnerGPUBind: MosaicSharedSurfaceBindCallback = {
    context, windowID, surfacePointer, width, height in
    guard let context, let surfacePointer else { return 0 }
    let client = Unmanaged<MosaicRunnerGPUClient>
        .fromOpaque(context).takeUnretainedValue()
    let surface = Unmanaged<IOSurface>
        .fromOpaque(surfacePointer).takeUnretainedValue()
    return client.bind(surface: surface,
                       windowID: windowID,
                       width: width,
                       height: height) ? 1 : 0
}

private let mosaicRunnerGPUPresent: MosaicSharedSurfacePresentCallback = {
    context, windowID, generation in
    guard let context else { return 0 }
    let client = Unmanaged<MosaicRunnerGPUClient>
        .fromOpaque(context).takeUnretainedValue()
    return client.present(windowID: windowID, generation: generation) ? 1 : 0
}

func mosaicInstallRunnerGPUTransport(endpoint: NSXPCListenerEndpoint?) {
    mosaicUninstallRunnerGPUTransport()
    guard let endpoint else { return }
    let client = MosaicRunnerGPUClient(endpoint: endpoint)
    mosaicRunnerGPUClient = client
    MOSAICSharedSurfaceTransportSetCallbacks(
        mosaicRunnerGPUBind,
        mosaicRunnerGPUPresent,
        Unmanaged.passUnretained(client).toOpaque()
    )
}

func mosaicUninstallRunnerGPUTransport() {
    // Clear callbacks before releasing the object referenced by their opaque
    // context. Graphics threads racing teardown then fail closed at transport.
    MOSAICSharedSurfaceTransportSetCallbacks(nil, nil, nil)
    mosaicRunnerGPUClient?.invalidate()
    mosaicRunnerGPUClient = nil
}
