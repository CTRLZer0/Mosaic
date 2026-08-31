/*
 * Mosaic — AOT runner shared GPU transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: connects the isolated runner to the anonymous host GPU endpoint and
 * installs indexed C shared-surface callbacks. Present waits for an explicit
 * host-Metal consumption acknowledgement, preventing IOSurface reuse races.
 * Changelog:
 * - 2026-09-01: propagate eager indexed capability unbind to the host.
 */
import Foundation
import IOSurface

@objc(MosaicGuestGPUTransportXPC)
private protocol MosaicGuestGPUTransportXPC {
    func bindIOSurface(_ surface: IOSurface,
                       windowID: UInt64,
                       surfaceIndex: UInt32,
                       width: UInt32,
                       height: UInt32)
    func unbindWindowID(_ windowID: UInt64,
                        surfaceIndex: UInt32)
    func presentWindowID(_ windowID: UInt64,
                         surfaceIndex: UInt32,
                         generation: UInt32,
                         withReply reply: @escaping (Bool) -> Void)
}

private typealias MosaicSharedSurfaceIndexedBindCallback = @convention(c) (
    UnsafeMutableRawPointer?, UInt64, UInt32, UnsafeMutableRawPointer?, UInt32, UInt32
) -> Int32
private typealias MosaicSharedSurfaceIndexedPresentCallback = @convention(c) (
    UnsafeMutableRawPointer?, UInt64, UInt32, UInt32
) -> Int32
private typealias MosaicSharedSurfaceIndexedUnbindCallback = @convention(c) (
    UnsafeMutableRawPointer?, UInt64, UInt32
) -> Int32

@_silgen_name("MOSAICSharedSurfaceTransportSetIndexedCallbacks")
private func MOSAICSharedSurfaceTransportSetIndexedCallbacks(
    _ bind: MosaicSharedSurfaceIndexedBindCallback?,
    _ present: MosaicSharedSurfaceIndexedPresentCallback?,
    _ context: UnsafeMutableRawPointer?
)

@_silgen_name("MOSAICSharedSurfaceTransportSetIndexedUnbindCallback")
private func MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(
    _ unbind: MosaicSharedSurfaceIndexedUnbindCallback?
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
            for: #selector(MosaicGuestGPUTransportXPC.bindIOSurface(_:windowID:surfaceIndex:width:height:)),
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
              surfaceIndex: UInt32,
              width: UInt32,
              height: UInt32) -> Bool {
        guard windowID != 0, surfaceIndex < 8, width != 0, height != 0,
              let proxy = proxy() else { return false }
        proxy.bindIOSurface(surface,
                           windowID: windowID,
                           surfaceIndex: surfaceIndex,
                           width: width,
                           height: height)
        return true
    }

    func unbind(windowID: UInt64, surfaceIndex: UInt32) -> Bool {
        guard windowID != 0, surfaceIndex < 8, let proxy = proxy() else { return false }
        proxy.unbindWindowID(windowID, surfaceIndex: surfaceIndex)
        return true
    }

    func present(windowID: UInt64,
                 surfaceIndex: UInt32,
                 generation: UInt32) -> Bool {
        guard windowID != 0, surfaceIndex < 8, generation != 0,
              let proxy = proxy() else { return false }

        // FIFO safety baseline. The host replies from the Metal command-buffer
        // completion handler, not merely when XPC receives the message. A short
        // bounded wait fails closed so a suspended/dead host cannot wedge guest
        // graphics forever. MTLSharedEvent will later replace this CPU wait.
        let semaphore = DispatchSemaphore(value: 0)
        let resultLock = NSLock()
        var consumed = false
        proxy.presentWindowID(windowID,
                              surfaceIndex: surfaceIndex,
                              generation: generation) { value in
            resultLock.lock()
            consumed = value
            resultLock.unlock()
            semaphore.signal()
        }
        guard semaphore.wait(timeout: .now() + 2.0) == .success else {
            markDisconnected()
            return false
        }
        resultLock.lock()
        let result = consumed
        resultLock.unlock()
        return result
    }

    func invalidate() {
        lock.lock()
        connected = false
        lock.unlock()
        connection.invalidate()
    }
}

nonisolated(unsafe) private var mosaicRunnerGPUClient: MosaicRunnerGPUClient?

private let mosaicRunnerGPUBind: MosaicSharedSurfaceIndexedBindCallback = {
    context, windowID, surfaceIndex, surfacePointer, width, height in
    guard let context, let surfacePointer else { return 0 }
    let client = Unmanaged<MosaicRunnerGPUClient>
        .fromOpaque(context).takeUnretainedValue()
    let surface = Unmanaged<IOSurface>
        .fromOpaque(surfacePointer).takeUnretainedValue()
    return client.bind(surface: surface,
                       windowID: windowID,
                       surfaceIndex: surfaceIndex,
                       width: width,
                       height: height) ? 1 : 0
}

private let mosaicRunnerGPUUnbind: MosaicSharedSurfaceIndexedUnbindCallback = {
    context, windowID, surfaceIndex in
    guard let context else { return 0 }
    let client = Unmanaged<MosaicRunnerGPUClient>
        .fromOpaque(context).takeUnretainedValue()
    return client.unbind(windowID: windowID, surfaceIndex: surfaceIndex) ? 1 : 0
}

private let mosaicRunnerGPUPresent: MosaicSharedSurfaceIndexedPresentCallback = {
    context, windowID, surfaceIndex, generation in
    guard let context else { return 0 }
    let client = Unmanaged<MosaicRunnerGPUClient>
        .fromOpaque(context).takeUnretainedValue()
    return client.present(windowID: windowID,
                          surfaceIndex: surfaceIndex,
                          generation: generation) ? 1 : 0
}

func mosaicInstallRunnerGPUTransport(endpoint: NSXPCListenerEndpoint?) {
    mosaicUninstallRunnerGPUTransport()
    guard let endpoint else { return }
    let client = MosaicRunnerGPUClient(endpoint: endpoint)
    mosaicRunnerGPUClient = client
    MOSAICSharedSurfaceTransportSetIndexedCallbacks(
        mosaicRunnerGPUBind,
        mosaicRunnerGPUPresent,
        Unmanaged.passUnretained(client).toOpaque()
    )
    MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(mosaicRunnerGPUUnbind)
}

func mosaicUninstallRunnerGPUTransport() {
    // Remove the lifecycle callback first. Shared surface destructors racing
    // teardown then fail locally instead of dereferencing a released client.
    MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(nil)
    MOSAICSharedSurfaceTransportSetIndexedCallbacks(nil, nil, nil)
    mosaicRunnerGPUClient?.invalidate()
    mosaicRunnerGPUClient = nil
}
