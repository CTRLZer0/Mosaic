/*
 * Mosaic — experimental ExtensionFoundation terminal process bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Defines Mosaic's terminal extension point and exposes a tiny C ABI
 *         for measuring AppExtensionProcess discovery, acquisition and XPC.
 * Changelog:
 * - 2026-08-30: make XPC continuation completion race-safe under Swift 6.
 * - 2026-08-30: initial iOS 26 terminal process benchmark backend.
 */
import Darwin
import ExtensionFoundation
import Foundation

private let mosaicTerminalProcessBundleIdentifier = "dev.mosaic.Mobile.TerminalProcess"

@available(iOS 26.0, *)
extension AppExtensionPoint {
    @Definition
    static var mosaicTerminalProcess: AppExtensionPoint {
        Name("MosaicTerminalProcess")
        UserInterface(false)
    }
}

@objc(MosaicTerminalProcessXPC)
private protocol MosaicTerminalProcessXPC {
    func ping(_ nonce: NSNumber, withReply reply: @escaping (NSNumber, NSNumber) -> Void)
}

private enum MosaicTerminalProcessError: LocalizedError {
    case extensionNotFound
    case proxyUnavailable
    case invalidReply

    var errorDescription: String? {
        switch self {
        case .extensionNotFound:
            return "MosaicTerminalProcess extension non trovata o non approvata."
        case .proxyUnavailable:
            return "Proxy XPC della terminal process extension non disponibile."
        case .invalidReply:
            return "Risposta XPC della terminal process extension non valida."
        }
    }
}

private func monotonicMilliseconds() -> Double {
    Double(DispatchTime.now().uptimeNanoseconds) / 1_000_000.0
}

private final class MosaicPingContinuationGate: @unchecked Sendable {
    typealias Value = (milliseconds: Double, pid: Int32)

    private let lock = NSLock()
    private var continuation: CheckedContinuation<Value, Error>?

    init(_ continuation: CheckedContinuation<Value, Error>) {
        self.continuation = continuation
    }

    func finish(_ result: Result<Value, Error>) {
        let target: CheckedContinuation<Value, Error>?
        lock.lock()
        target = continuation
        continuation = nil
        lock.unlock()
        target?.resume(with: result)
    }
}

@available(iOS 26.0, *)
private func ping(
    connection: NSXPCConnection,
    nonce: UInt64
) async throws -> (milliseconds: Double, pid: Int32) {
    let started = monotonicMilliseconds()
    return try await withCheckedThrowingContinuation { continuation in
        let gate = MosaicPingContinuationGate(continuation)
        guard let proxy = connection.remoteObjectProxyWithErrorHandler({ error in
            gate.finish(.failure(error))
        }) as? MosaicTerminalProcessXPC else {
            gate.finish(.failure(MosaicTerminalProcessError.proxyUnavailable))
            return
        }
        proxy.ping(NSNumber(value: nonce)) { echoed, pidValue in
            guard echoed.uint64Value == nonce else {
                gate.finish(.failure(MosaicTerminalProcessError.invalidReply))
                return
            }
            gate.finish(.success((monotonicMilliseconds() - started, pidValue.int32Value)))
        }
    }
}

@available(iOS 26.0, *)
private func acquireProcess(
    identity: AppExtensionIdentity,
    interruptionCounter: MosaicInterruptionCounter
) async throws -> (AppExtensionProcess, NSXPCConnection, Double, Double) {
    let processStarted = monotonicMilliseconds()
    let process = try await AppExtensionProcess(configuration: .init(
        appExtensionIdentity: identity,
        onInterruption: {
            interruptionCounter.increment()
        }
    ))
    let processMilliseconds = monotonicMilliseconds() - processStarted

    let xpcStarted = monotonicMilliseconds()
    let connection = try process.makeXPCConnection()
    connection.remoteObjectInterface = NSXPCInterface(with: MosaicTerminalProcessXPC.self)
    connection.resume()
    let xpcMilliseconds = monotonicMilliseconds() - xpcStarted
    return (process, connection, processMilliseconds, xpcMilliseconds)
}

private final class MosaicInterruptionCounter: @unchecked Sendable {
    private let lock = NSLock()
    private var value = 0

    func increment() {
        lock.lock()
        value += 1
        lock.unlock()
    }

    func snapshot() -> Int {
        lock.lock()
        defer { lock.unlock() }
        return value
    }
}

private final class MosaicBenchmarkResultBox: @unchecked Sendable {
    private let lock = NSLock()
    private var storage = ""

    func store(_ text: String) {
        lock.lock()
        storage = text
        lock.unlock()
    }

    func load() -> String {
        lock.lock()
        defer { lock.unlock() }
        return storage
    }
}

@available(iOS 26.0, *)
private func runBenchmark(warmIterations: Int) async -> String {
    let monitorStarted = monotonicMilliseconds()
    do {
        let monitor = try await AppExtensionPoint.Monitor(
            appExtensionPoint: AppExtensionPoint.mosaicTerminalProcess
        )
        let discoveryMilliseconds = monotonicMilliseconds() - monitorStarted
        guard let identity = monitor.identities.first(where: {
            $0.bundleIdentifier == mosaicTerminalProcessBundleIdentifier
        }) else {
            throw MosaicTerminalProcessError.extensionNotFound
        }

        let interruptions = MosaicInterruptionCounter()
        let (process, connection, processMilliseconds, xpcMilliseconds) = try await acquireProcess(
            identity: identity,
            interruptionCounter: interruptions
        )
        defer {
            connection.invalidate()
            process.invalidate()
        }

        let first = try await ping(connection: connection, nonce: 0x4d4f53414943)
        var samples: [Double] = []
        samples.reserveCapacity(warmIterations)
        var stablePID = true
        for index in 0..<warmIterations {
            let sample = try await ping(
                connection: connection,
                nonce: UInt64(index) &+ 0x1000
            )
            samples.append(sample.milliseconds)
            if sample.pid != first.pid { stablePID = false }
        }

        let sorted = samples.sorted()
        let average = samples.isEmpty ? 0.0 : samples.reduce(0.0, +) / Double(samples.count)
        let p50 = sorted.isEmpty ? 0.0 : sorted[sorted.count / 2]
        let p95Index = sorted.isEmpty ? 0 : min(sorted.count - 1,
            Int(Double(sorted.count - 1) * 0.95))
        let p95 = sorted.isEmpty ? 0.0 : sorted[p95Index]

        return String(format: """
ExtensionFoundation terminal process benchmark
backend: AppExtensionProcess + NSXPCConnection
extension: %@
pid: %d
monitor discovery: %.3f ms
process acquire: %.3f ms
XPC connection: %.3f ms
first ping: %.3f ms
warm pings: %d
warm avg: %.3f ms
warm p50: %.3f ms
warm p95: %.3f ms
stable pid: %@
interruptions: %d
note: invalidate() releases Mosaic's process reference; iOS may retain/reuse the extension process.
""",
            identity.bundleIdentifier,
            first.pid,
            discoveryMilliseconds,
            processMilliseconds,
            xpcMilliseconds,
            first.milliseconds,
            warmIterations,
            average,
            p50,
            p95,
            stablePID ? "yes" : "no",
            interruptions.snapshot()
        )
    } catch {
        return "ExtensionFoundation terminal process benchmark failed: \(error.localizedDescription)\n"
    }
}

@_cdecl("MOSAICExperimentalExtensionProcessAvailable")
public func MOSAICExperimentalExtensionProcessAvailable() -> Bool {
    if #available(iOS 26.0, *) {
        return true
    }
    return false
}

@_cdecl("MOSAICExperimentalExtensionProcessBenchmark")
public func MOSAICExperimentalExtensionProcessBenchmark(
    _ warmIterations: Int32
) -> UnsafeMutablePointer<CChar>? {
    guard #available(iOS 26.0, *) else {
        return strdup("ExtensionFoundation terminal process backend requires iOS 26 or later.\n")
    }

    let iterations = max(1, min(Int(warmIterations), 1000))
    let semaphore = DispatchSemaphore(value: 0)
    let result = MosaicBenchmarkResultBox()
    Task.detached(priority: .userInitiated) {
        result.store(await runBenchmark(warmIterations: iterations))
        semaphore.signal()
    }
    semaphore.wait()
    return strdup(result.load())
}
