/*
 * Mosaic — AOT guest runner extension
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: loads prepared guest images and provides their process ABI bridge.
 * Changelog:
 * - 2026-08-29 — make fatal-signal logging async-signal-safe and remove steady-state fsync/heartbeat overhead.
 * - 2026-08-29 — make verbose Qt/guest diagnostics explicit opt-in and canonicalize staged source roots.
 * - 2026-08-29 — wipe private runner state per generation and terminate after terminal response.
 * - 2026-08-29 — bind requests and transport environment to the signed slot identity/generation.
 * - 2026-08-28 — pass the process environment to guest main entry points.
 * - 2026-08-28 — disable Qt's macOS foreground transform inside iOS guests.
 */

import Darwin
import Foundation

nonisolated(unsafe) private var mosaicCrashLogFD: Int32 = -1
nonisolated(unsafe) private var mosaicCrashOld: [Int32: (@convention(c) (Int32) -> Void)?] = [:]
private let mosaicCrashSignals: [Int32] = [SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP]

private func mosaicDiagnosticsEnabled() -> Bool {
    guard let raw = getenv("MOSAIC_DIAGNOSTICS") else { return false }
    switch String(cString: raw).lowercased() {
    case "1", "true", "on", "yes": return true
    default: return false
    }
}

// Fatal-signal context is deliberately tiny. backtrace(), symbolication,
// Foundation, locks and fsync are not async-signal-safe and can deadlock when
// the signal was raised while malloc/dyld/Foundation already held a lock. The
// persistent log gets a deterministic terminal marker; richer diagnostics are
// collected by normal runner paths before/after execution where it is safe.
private let mosaicCrashHandler: @convention(c) (Int32) -> Void = { signal in
    let fd = mosaicCrashLogFD
    if fd >= 0 {
        let message: StaticString
        switch signal {
        case SIGSEGV: message = "[MosaicRunner] guest fatal signal: SIGSEGV\n"
        case SIGBUS: message = "[MosaicRunner] guest fatal signal: SIGBUS\n"
        case SIGABRT: message = "[MosaicRunner] guest fatal signal: SIGABRT\n"
        case SIGILL: message = "[MosaicRunner] guest fatal signal: SIGILL\n"
        case SIGFPE: message = "[MosaicRunner] guest fatal signal: SIGFPE\n"
        case SIGTRAP: message = "[MosaicRunner] guest fatal signal: SIGTRAP\n"
        default: message = "[MosaicRunner] guest fatal signal: unknown\n"
        }
        message.withUTF8Buffer { bytes in
            _ = write(fd, bytes.baseAddress, bytes.count)
        }
    }
    _exit(128 + signal)
}

private final class MainThreadProbe: @unchecked Sendable {
    private let lock = NSLock()
    private var tickCount = 0
    private var stopped = false

    var count: Int {
        lock.lock()
        defer { lock.unlock() }
        return tickCount
    }

    func arm(period: TimeInterval) {
        DispatchQueue.main.asyncAfter(deadline: .now() + period) { [weak self] in
            guard let self else { return }
            guard !self.isStopped() else { return }
            self.lock.lock()
            self.tickCount += 1
            self.lock.unlock()
            self.arm(period: period)
        }
    }

    private func isStopped() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return stopped
    }

    func stop() {
        lock.lock()
        stopped = true
        lock.unlock()
    }
}

private func mosaicResidentMemoryMB() -> UInt64 {
    var info = mach_task_basic_info()
    var count = mach_msg_type_number_t(
        MemoryLayout<mach_task_basic_info>.size / MemoryLayout<natural_t>.size
    )
    let result = withUnsafeMutablePointer(to: &info) { pointer in
        pointer.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
            task_info(
                mach_task_self_,
                task_flavor_t(MACH_TASK_BASIC_INFO),
                $0,
                &count
            )
        }
    }
    guard result == KERN_SUCCESS else { return 0 }
    return UInt64(info.resident_size) / (1024 * 1024)
}

final class MosaicAOTRunnerHandler: NSObject, NSExtensionRequestHandling {
    private var loadedCompatibilityBundles: [Bundle] = []

    func beginRequest(with context: NSExtensionContext) {
        guard let identity = MosaicRunnerSlotIdentity.current() else {
            context.cancelRequest(withError: runnerError(
                "Runner non isolato: questa build non possiede una identità Slot0…Slot3 valida."
            ))
            return
        }
        guard
            let item = context.inputItems.first as? NSExtensionItem,
            let request = item.userInfo,
            let generation = identity.validate(request: request),
            let requestID = request["requestID"] as? String,
            let sourceBundlePath = request["guestBundlePath"] as? String,
            let bundleCacheKey = request["bundleCacheKey"] as? String,
            let executableRelativePath = request["executableRelativePath"] as? String,
            let groupURL = FileManager.default.containerURL(
                forSecurityApplicationGroupIdentifier: identity.appGroupIdentifier
            )
        else {
            context.cancelRequest(withError: runnerError(
                "Richiesta runner non valida o non appartenente a questa slot/generazione."
            ))
            return
        }

        let responseURL = groupURL
            .appendingPathComponent("MosaicRunner/responses", isDirectory: true)
            .appendingPathComponent("\(requestID).plist")
        let outputURL = groupURL
            .appendingPathComponent("MosaicRunner/output", isDirectory: true)
            .appendingPathComponent("\(requestID).log")
        let startedAt = Date()

        do {
            // The app-group is host-sanitized after confirmed termination, but
            // the extension also has a private container invisible to the host.
            // Purge it before every accepted generation so cached guest images,
            // files and marker state can never cross application leases.
            try resetPrivateGenerationRoot(generation: generation)
            try prepareOutput(at: outputURL)
            try writeProgress(
                phase: "staging",
                message: "Preparazione del guest nel runner isolato…",
                startedAt: startedAt,
                to: responseURL
            )
            let executableURL = try stageBundle(
                sourceBundlePath: sourceBundlePath,
                groupURL: groupURL,
                cacheKey: bundleCacheKey,
                executableRelativePath: executableRelativePath
            )
            try writeProgress(
                phase: "dlopen",
                message: "Firma accettata; caricamento Mach-O con dyld…",
                startedAt: startedAt,
                to: responseURL
            )
            let runGuest: () throws -> Int32 = {
                if let guestEnvironment = request["guestEnvironment"] as? [String: String] {
                    for (key, value) in guestEnvironment {
                        setenv(key, value, 1)
                    }
                }

                setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)
                setenv("MOSAIC_RUNNER_SLOT", String(identity.slotIndex), 1)
                setenv("MOSAIC_RUNNER_GENERATION", String(generation), 1)
                setenv("MOSAIC_GUEST_EXECUTABLE_PATH", executableURL.path, 1)
                let guestBundleURL = executableURL
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                setenv("MOSAIC_GUEST_BUNDLE_PATH", guestBundleURL.path, 1)
                setenv("MOSAIC_GUEST_FRAME_KEY", requestID, 1)

                if getenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM") == nil {
                    setenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1", 1)
                }
                if mosaicDiagnosticsEnabled() {
                    setenv("QT_DEBUG_PLUGINS", "1", 1)
                    setenv("QT_LOGGING_RULES", "qt.qpa.*=true", 1)
                } else {
                    setenv("QT_DEBUG_PLUGINS", "0", 1)
                    setenv("QT_LOGGING_RULES", "qt.qpa.*=false", 1)
                }

                let openglShimPath = Bundle.main.bundleURL
                    .appendingPathComponent("Frameworks/MC.framework/MC").path
                setenv("MOSAIC_OPENGL_SHIM_PATH", openglShimPath, 1)
                // Compatibility providers are signed inside this runner
                // extension. Expose their immutable directory to the C
                // sandbox fast path so the guest can load the shims without
                // widening access to arbitrary container paths.
                let runnerFrameworksPath = Bundle.main.bundleURL
                    .appendingPathComponent("Frameworks", isDirectory: true).path
                setenv("MOSAIC_RUNNER_FRAMEWORKS_PATH", runnerFrameworksPath, 1)

                let previousWorkingDirectory = FileManager.default.currentDirectoryPath
                let guestWorkingDirectory = executableURL.deletingLastPathComponent().path
                guard FileManager.default.changeCurrentDirectoryPath(guestWorkingDirectory) else {
                    throw self.runnerError(
                        "Impossibile impostare la directory del guest: \(guestWorkingDirectory)"
                    )
                }
                defer {
                    _ = FileManager.default.changeCurrentDirectoryPath(previousWorkingDirectory)
                }

                return try self.captureOutput(to: outputURL) {
                    try? self.writeProgress(
                        phase: "running",
                        message: "Runner isolato; caricamento del guest…",
                        startedAt: startedAt,
                        to: responseURL
                    )

                    let loadedShims = self.installCompatibilityShims()
                    let prelude = "[MosaicRunner] slot=\(identity.slotIndex) generation=\(generation) cwd=\(guestWorkingDirectory) shim=\(loadedShims.joined(separator: ","))\n"
                    prelude.withCString { bytes in
                        _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                    }

                    guard let handle = dlopen(executableURL.path, RTLD_LAZY | RTLD_GLOBAL) else {
                        let reason = dlerror().map { String(cString: $0) }
                            ?? "dyld non ha fornito dettagli."
                        throw self.runnerError("dlopen: \(reason)")
                    }
                    try self.writeProgress(
                        phase: "symbols",
                        message: "Mach-O caricato; ricerca dell’entry point…",
                        startedAt: startedAt,
                        to: responseURL
                    )
                    guard let symbol = dlsym(handle, "main") else {
                        throw self.runnerError("Il guest non esporta il simbolo main.")
                    }

                    typealias GuestMain = @convention(c) (
                        Int32,
                        UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
                        UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?
                    ) -> Int32
                    typealias GuestGLFWGetError = @convention(c) (
                        UnsafeMutablePointer<UnsafePointer<CChar>?>?
                    ) -> Int32
                    let entry = unsafeBitCast(symbol, to: GuestMain.self)
                    let glfwGetError = dlsym(handle, "glfwGetError").map {
                        unsafeBitCast($0, to: GuestGLFWGetError.self)
                    }
                    let argument = strdup(executableURL.path)
                    defer { free(argument) }
                    var arguments: [UnsafeMutablePointer<CChar>?] = [argument, nil]
                    try self.writeProgress(
                        phase: "running",
                        message: "Entry point avviato nel runner AOT (main thread).",
                        startedAt: startedAt,
                        to: responseURL
                    )
                    let exitCode = arguments.withUnsafeMutableBufferPointer { buffer in
                        entry(1, buffer.baseAddress, environ)
                    }
                    if exitCode != 0, let glfwGetError {
                        var description: UnsafePointer<CChar>?
                        let errorCode = glfwGetError(&description)
                        let message = description.map { String(cString: $0) }
                            ?? "nessuna descrizione"
                        let diagnostic = String(
                            format: "[MosaicRunner] GLFW error 0x%08X: %@\n",
                            errorCode,
                            message
                        )
                        diagnostic.withCString { bytes in
                            _ = write(STDERR_FILENO, bytes, strlen(bytes))
                        }
                    }
                    return exitCode
                }
            }
            let exitCode: Int32
            if Thread.isMainThread {
                exitCode = try runGuest()
            } else {
                exitCode = try DispatchQueue.main.sync(execute: runGuest)
            }
            try writeResponse([
                "state": "completed",
                "title": "Guest terminato",
                "message": "Exit code \(exitCode)",
                "exitCode": exitCode,
                "duration": Date().timeIntervalSince(startedAt),
                "runnerSlot": identity.slotIndex,
                "runnerGeneration": generation,
            ], to: responseURL)
            context.completeRequest(returningItems: nil)
            // A completed extension request is not guaranteed to destroy the
            // PlugInKit process. Force process teardown after publishing the
            // terminal state: the next generation must start with a fresh heap,
            // dyld namespace, Objective-C registry and compatibility globals.
            fflush(nil)
            _exit(0)
        } catch {
            try? writeResponse([
                "state": "error",
                "title": "Avvio guest fallito",
                "message": error.localizedDescription,
                "runnerSlot": identity.slotIndex,
                "runnerGeneration": generation,
            ], to: responseURL)
            context.cancelRequest(withError: error)
            fflush(nil)
            _exit(1)
        }
    }

    private func resetPrivateGenerationRoot(generation: UInt64) throws {
        let fileManager = FileManager.default
        let root = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
            .appendingPathComponent("Documents/MosaicRunner", isDirectory: true)
        if fileManager.fileExists(atPath: root.path) {
            try fileManager.removeItem(at: root)
        }
        try fileManager.createDirectory(at: root, withIntermediateDirectories: true)
        try String(generation).write(
            to: root.appendingPathComponent("generation"),
            atomically: true,
            encoding: .utf8
        )
    }

    private func prepareOutput(at url: URL) throws {
        try FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true
        )
        if !FileManager.default.fileExists(atPath: url.path) {
            guard FileManager.default.createFile(
                atPath: url.path,
                contents: nil,
                attributes: [.posixPermissions: 0o600]
            ) else {
                throw runnerError("Impossibile creare il log del runner.")
            }
        }
    }

    private func captureOutput(to url: URL, run: () throws -> Int32) throws -> Int32 {
        let output = try FileHandle(forWritingTo: url)
        try output.seekToEnd()
        let crashLogFD = open(url.path, O_WRONLY | O_APPEND | O_CLOEXEC)
        guard crashLogFD >= 0 else {
            try? output.close()
            throw runnerError("Impossibile aprire il log del runner.")
        }
        let pipe = Pipe()
        let savedStdout = dup(STDOUT_FILENO)
        let savedStderr = dup(STDERR_FILENO)
        guard savedStdout >= 0, savedStderr >= 0 else {
            close(crashLogFD)
            try? output.close()
            throw runnerError("Impossibile catturare stdout/stderr del guest.")
        }

        let outputLock = NSLock()
        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            guard !data.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            outputLock.lock()
            // FileHandle writes into the kernel page cache. Do not synchronize
            // every stdout/stderr chunk: Qt plugin traces can otherwise turn a
            // launch into hundreds of forced-storage flushes per second.
            try? output.write(contentsOf: data)
            outputLock.unlock()
        }

        fflush(nil)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDOUT_FILENO)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDERR_FILENO)
        installCrashLogging(to: crashLogFD)

        outputLock.lock()
        try? output.write(contentsOf: Data("[MosaicRunner] stream attivo: stdout/stderr del guest canalizzati\n".utf8))
        outputLock.unlock()

        let diagnostics = mosaicDiagnosticsEnabled()
        let mainProbe: MainThreadProbe? = diagnostics ? MainThreadProbe() : nil
        mainProbe?.arm(period: 5.0)
        defer { mainProbe?.stop() }

        let startedTick = Date()
        let heartbeat: DispatchSourceTimer? = diagnostics
            ? DispatchSource.makeTimerSource(queue: .global(qos: .utility))
            : nil
        if let heartbeat {
            heartbeat.schedule(deadline: .now() + 5.0, repeating: 5.0, leeway: .milliseconds(500))
            heartbeat.setEventHandler {
                let elapsed = Int(Date().timeIntervalSince(startedTick))
                let availableMB = os_proc_available_memory() / (1024 * 1024)
                let residentMB = mosaicResidentMemoryMB()
                outputLock.lock()
                try? output.write(contentsOf: Data("[MosaicRunner] heartbeat t=\(elapsed)s rss=\(residentMB)MB avail=\(availableMB)MB main=\(mainProbe?.count ?? 0)\n".utf8))
                outputLock.unlock()
            }
            heartbeat.resume()
        }

        defer {
            heartbeat?.cancel()
            fflush(nil)
            dup2(savedStdout, STDOUT_FILENO)
            dup2(savedStderr, STDERR_FILENO)
            close(savedStdout)
            close(savedStderr)
            try? pipe.fileHandleForWriting.close()
            usleep(20_000)
            pipe.fileHandleForReading.readabilityHandler = nil
            outputLock.lock()
            try? output.synchronize()
            outputLock.unlock()
            try? output.close()
            restoreCrashLogging()
            close(crashLogFD)
        }

        do {
            return try run()
        } catch {
            let diagnostic = "[MosaicRunner] runner error: \(error.localizedDescription)\n"
            diagnostic.withCString { bytes in
                _ = write(STDERR_FILENO, bytes, strlen(bytes))
            }
            throw error
        }
    }

    private func writeProgress(
        phase: String,
        message: String,
        startedAt: Date,
        to url: URL
    ) throws {
        try writeResponse([
            "state": "progress",
            "phase": phase,
            "title": "Avvio guest",
            "message": message,
            "duration": Date().timeIntervalSince(startedAt),
        ], to: url)
    }

    private func stageBundle(
        sourceBundlePath: String,
        groupURL: URL,
        cacheKey: String,
        executableRelativePath: String
    ) throws -> URL {
        let fileManager = FileManager.default
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "._-"))
        guard !cacheKey.isEmpty,
              cacheKey.count <= 160,
              cacheKey.unicodeScalars.allSatisfy({ allowed.contains($0) }),
              !executableRelativePath.hasPrefix("/"),
              executableRelativePath.count <= 1024,
              !executableRelativePath.split(separator: "/").contains("..")
        else {
            throw runnerError("Percorso del bundle guest non valido.")
        }

        // standardizedFileURL is lexical. Resolve symlinks before the boundary
        // comparison so an app-group symlink cannot redirect staging into a
        // different container or system location.
        let sourceBundle = URL(fileURLWithPath: sourceBundlePath, isDirectory: true)
            .resolvingSymlinksInPath()
            .standardizedFileURL
        let allowedSourceRootURL = groupURL
            .appendingPathComponent("MosaicRunner/bundles", isDirectory: true)
            .resolvingSymlinksInPath()
            .standardizedFileURL
        let allowedSourceRoot = allowedSourceRootURL.path.hasSuffix("/")
            ? allowedSourceRootURL.path
            : allowedSourceRootURL.path + "/"
        guard sourceBundle.path.hasPrefix(allowedSourceRoot) else {
            throw runnerError("Il bundle guest non proviene dal contenitore della runner slot.")
        }

        let bundlesRoot = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
            .appendingPathComponent("Documents/MosaicRunner/Bundles", isDirectory: true)
        let destinationRoot = bundlesRoot.appendingPathComponent(cacheKey, isDirectory: true)
        let destinationBundle = destinationRoot
            .appendingPathComponent("Guest.app", isDirectory: true)
        let destinationExecutable = destinationBundle
            .appendingPathComponent(executableRelativePath)
        let marker = destinationRoot.appendingPathComponent("ready.version")
        if fileManager.fileExists(atPath: destinationExecutable.path),
           (try? String(contentsOf: marker, encoding: .utf8)) == cacheKey {
            return destinationExecutable
        }

        try fileManager.createDirectory(at: bundlesRoot, withIntermediateDirectories: true)
        let temporaryRoot = bundlesRoot.appendingPathComponent(
            ".\(cacheKey).\(UUID().uuidString).tmp",
            isDirectory: true
        )
        try? fileManager.removeItem(at: temporaryRoot)
        try fileManager.createDirectory(at: temporaryRoot, withIntermediateDirectories: true)
        let temporaryBundle = temporaryRoot.appendingPathComponent("Guest.app", isDirectory: true)
        do {
            try fileManager.copyItem(at: sourceBundle, to: temporaryBundle)
            try cacheKey.write(
                to: temporaryRoot.appendingPathComponent("ready.version"),
                atomically: true,
                encoding: .utf8
            )
            try? fileManager.removeItem(at: destinationRoot)
            try fileManager.moveItem(at: temporaryRoot, to: destinationRoot)
        } catch {
            try? fileManager.removeItem(at: temporaryRoot)
            throw error
        }

        try fileManager.setAttributes(
            [.posixPermissions: 0o755],
            ofItemAtPath: destinationExecutable.path
        )
        return destinationExecutable
    }

    private func writeResponse(_ response: [String: Any], to url: URL) throws {
        try FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(),
            withIntermediateDirectories: true
        )
        let data = try PropertyListSerialization.data(
            fromPropertyList: response,
            format: .binary,
            options: 0
        )
        try data.write(to: url, options: .atomic)
    }

    private func installCompatibilityShims() -> [String] {
        loadedCompatibilityBundles.removeAll(keepingCapacity: true)
        let bundledFrameworksURL = Bundle.main.bundleURL.appendingPathComponent("Frameworks", isDirectory: true)
        let shimCandidates = [
            bundledFrameworksURL.appendingPathComponent("MosaicAppKitCompat.framework/MosaicAppKitCompat").path,
            bundledFrameworksURL.appendingPathComponent("MC.framework/MC").path,
            bundledFrameworksURL.appendingPathComponent("M2.framework/M2").path,
            bundledFrameworksURL.appendingPathComponent("CFN.framework/CFN").path,
            bundledFrameworksURL.appendingPathComponent("MI.framework/MI").path,
            bundledFrameworksURL.appendingPathComponent("MH.framework/MH").path,
            bundledFrameworksURL.appendingPathComponent("M8.framework/M8").path,
            bundledFrameworksURL.appendingPathComponent("MQ.framework/MQ").path,
            bundledFrameworksURL.appendingPathComponent("MS.framework/MS").path,
            bundledFrameworksURL.appendingPathComponent("MT.framework/MT").path,
            bundledFrameworksURL.appendingPathComponent("ColorSync.framework/ColorSync").path,
            bundledFrameworksURL.appendingPathComponent("MV.framework/MV").path,
            bundledFrameworksURL.appendingPathComponent("MW.framework/MW").path,
            bundledFrameworksURL.appendingPathComponent("MZ.framework/MZ").path,
            bundledFrameworksURL.appendingPathComponent("MHIT.framework/MHIT").path,
            bundledFrameworksURL.appendingPathComponent("MosaicIOKitShim.framework/MosaicIOKitShim").path,
        ]
        var loaded: [String] = []
        for candidate in shimCandidates {
            guard FileManager.default.fileExists(atPath: candidate) else {
                continue
            }
            if let providerHandle = dlopen(candidate, RTLD_NOW | RTLD_GLOBAL) {
                let frameworkURL = URL(fileURLWithPath: candidate).deletingLastPathComponent()
                let isCoreGraphicsProvider = candidate.hasSuffix("/MT.framework/MT")
                let coreGraphicsSymbol = isCoreGraphicsProvider &&
                    dlsym(providerHandle, "CGDisplayMirrorsDisplay") != nil
                    ? "symbol" : ""
                if let bundle = Bundle(url: frameworkURL) {
                    loadedCompatibilityBundles.append(bundle)
                    let identifier = bundle.bundleIdentifier ?? "-"
                    loaded.append("\(frameworkURL.deletingPathExtension().lastPathComponent)[\(identifier)\(coreGraphicsSymbol)]")
                } else {
                    let name = URL(fileURLWithPath: candidate).deletingPathExtension().lastPathComponent
                    loaded.append("\(name)[\(coreGraphicsSymbol)]")
                }
            } else {
                let frameworkName = URL(fileURLWithPath: candidate)
                    .deletingLastPathComponent()
                    .deletingPathExtension()
                    .lastPathComponent
                let reason = dlerror().map { String(cString: $0) }
                    ?? "dyld non ha fornito dettagli"
                loaded.append("\(frameworkName)[load failed: \(reason)]")
            }
        }
        let coreGraphicsDisplayProvider = dlsym(nil, "CGDisplayMirrorsDisplay") != nil
            ? "available" : "missing"
        loaded.append("CGDisplayMirrorsDisplay[\(coreGraphicsDisplayProvider)]")
        return loaded
    }

    private func installCrashLogging(to fd: Int32) {
        mosaicCrashLogFD = fd
        for signalNumber in mosaicCrashSignals {
            mosaicCrashOld[signalNumber] = signal(signalNumber, mosaicCrashHandler)
        }
    }

    private func restoreCrashLogging() {
        for (signalNumber, previous) in mosaicCrashOld {
            signal(signalNumber, previous)
        }
        mosaicCrashOld.removeAll()
        mosaicCrashLogFD = -1
    }

    private func runnerError(_ message: String) -> NSError {
        NSError(
            domain: "dev.mosaic.runner",
            code: 1,
            userInfo: [NSLocalizedDescriptionKey: message]
        )
    }
}
