/*
 * Mosaic — isolated Apple guest runner extension
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: loads prepared Apple guest images and provides their process ABI bridge.
 * Changelog:
 * - 2026-09-01 — execute staged Legacy32 .mo32 artifacts through the full-AOT runner bridge.
 * - 2026-08-31 — resolve non-exported guest entry points through LC_MAIN after dlopen.
 * - 2026-08-31 — align Foundation and CoreFoundation main-bundle context for native guests.
 * - 2026-08-31 — activate/shutdown the shared per-window backend inside the generation-bound launch scope.
 * - 2026-08-31 — bootstrap native iOS/iPadOS apps in the existing generation-bound runner.
 * - 2026-08-31 — bind native Documents/Library state to the shared per-app VFS AppData root.
 * - 2026-08-29 — validate/forward guest argv and wipe private runner state per generation.
 * - 2026-08-29 — bind requests and transport environment to the signed slot identity/generation.
 * - 2026-08-30 — persist guest stdout/stderr directly so abort() cannot drop the log.
 */

import Darwin
import Foundation

@_silgen_name("MosaicRunnerInstallGuestMainBundle")
private func MosaicRunnerInstallGuestMainBundle(_ bundlePath: UnsafePointer<CChar>) -> Int32

@_silgen_name("MosaicAOTInstallGuestCFBundle")
private func MosaicAOTInstallGuestCFBundle(_ bundlePath: UnsafePointer<CChar>) -> Int32

@_silgen_name("MosaicAOTResolveGuestEntryPoint")
private func MosaicAOTResolveGuestEntryPoint(
    _ imagePath: UnsafePointer<CChar>
) -> UnsafeMutableRawPointer?

@_silgen_name("MosaicRunnerActivateNativeRuntimeBridge")
private func MosaicRunnerActivateNativeRuntimeBridge()

@_silgen_name("MosaicRunnerShutdownNativeRuntimeBridge")
private func MosaicRunnerShutdownNativeRuntimeBridge()

@_silgen_name("MosaicLegacy32RunPreparedGuest")
private func MosaicLegacy32RunPreparedGuest(
    _ bundlePath: UnsafePointer<CChar>,
    _ artifactPath: UnsafePointer<CChar>,
    _ carrierPath: UnsafePointer<CChar>,
    _ mainGuestPath: UnsafePointer<CChar>,
    _ argc: Int32,
    _ argv: UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?,
    _ errorBuffer: UnsafeMutablePointer<CChar>?,
    _ errorCapacity: Int
) -> Int32

nonisolated(unsafe) private var mosaicCrashLogFD: Int32 = -1
nonisolated(unsafe) private var mosaicCrashOld: [Int32: (@convention(c) (Int32) -> Void)?] = [:]
private let mosaicCrashSignals: [Int32] = [SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP]
private let mosaicMaxGuestArgumentCount = 256
private let mosaicMaxGuestArgumentLength = 16 * 1024
private let mosaicMaxGuestArgumentBytes = 128 * 1024
private let mosaicCrashFrameCapacity: Int32 = 64
private let mosaicVFSAppGroupIdentifier = "group.dev.mosaic.vfs"
private let mosaicLegacy32CarrierRelativePath = ".MosaicRuntime/guest-aot32.dylib"
nonisolated(unsafe) private let mosaicCrashFrameStorage: UnsafeMutablePointer<UnsafeMutableRawPointer?> = {
    let storage = UnsafeMutablePointer<UnsafeMutableRawPointer?>.allocate(capacity: 64)
    storage.initialize(repeating: nil, count: 64)
    return storage
}()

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
            if let base = bytes.baseAddress { _ = write(fd, base, bytes.count) }
        }
        let stackHeader: StaticString = "[MosaicRunner] crash backtrace:\n"
        stackHeader.withUTF8Buffer { bytes in
            if let base = bytes.baseAddress { _ = write(fd, base, bytes.count) }
        }
        let frameCount = backtrace(mosaicCrashFrameStorage, mosaicCrashFrameCapacity)
        if frameCount > 0 { backtrace_symbols_fd(mosaicCrashFrameStorage, frameCount, fd) }
        _ = fsync(fd)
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
            task_info(mach_task_self_, task_flavor_t(MACH_TASK_BASIC_INFO), $0, &count)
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
        let legacy32Guest = executableRelativePath == mosaicLegacy32CarrierRelativePath
        let nativeMobileGuest = !legacy32Guest && !executableRelativePath.hasPrefix("Contents/MacOS/")
        let appleMobileGuest = nativeMobileGuest || legacy32Guest
        let guestKind = legacy32Guest ? "legacy32" : (nativeMobileGuest ? "uikit" : "macos")

        do {
            let guestArguments = try validatedGuestArguments(request: request)
            try resetPrivateGenerationState(
                generation: generation,
                nativeMobileGuest: appleMobileGuest
            )
            try prepareOutput(at: outputURL)
            try writeProgress(
                phase: "staging",
                message: legacy32Guest
                    ? "Preparazione dell'app ARM32 full-AOT nel runner isolato…"
                    : (nativeMobileGuest
                        ? "Preparazione dell'app iOS/iPadOS nel runner isolato…"
                        : "Preparazione del guest nel runner isolato…"),
                startedAt: startedAt,
                to: responseURL
            )
            let executableURL = try stageBundle(
                sourceBundlePath: sourceBundlePath,
                groupURL: groupURL,
                cacheKey: bundleCacheKey,
                executableRelativePath: executableRelativePath,
                nativeMobileGuest: appleMobileGuest
            )
            let guestBundleURL: URL
            if legacy32Guest {
                guestBundleURL = executableURL
                    .deletingLastPathComponent() // .MosaicRuntime
                    .deletingLastPathComponent() // Guest.app
            } else if nativeMobileGuest {
                guestBundleURL = executableURL.deletingLastPathComponent()
            } else {
                guestBundleURL = executableURL
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
            }
            let runnerBundleURL = Bundle.main.bundleURL

            if appleMobileGuest {
                try configureNativeMobileDataContainer(for: guestBundleURL)
                let installedFoundation = guestBundleURL.path.withCString {
                    MosaicRunnerInstallGuestMainBundle($0)
                }
                guard installedFoundation != 0 else {
                    throw runnerError("Impossibile installare il bundle iOS/iPadOS come main bundle Foundation.")
                }
                let installedCoreFoundation = guestBundleURL.path.withCString {
                    MosaicAOTInstallGuestCFBundle($0)
                }
                guard installedCoreFoundation != 0 else {
                    throw runnerError("Impossibile installare il bundle iOS/iPadOS come main bundle CoreFoundation.")
                }
            }

            try writeProgress(
                phase: "dlopen",
                message: legacy32Guest
                    ? "Firma accettata; preparazione del carrier AArch64 immutabile…"
                    : (nativeMobileGuest
                        ? "Firma accettata; caricamento dell'app nativa con dyld…"
                        : "Firma accettata; caricamento Mach-O con dyld…"),
                startedAt: startedAt,
                to: responseURL
            )
            let runGuest: () throws -> Int32 = {
                if let guestEnvironment = request["guestEnvironment"] as? [String: String],
                   !appleMobileGuest {
                    for (key, value) in guestEnvironment { setenv(key, value, 1) }
                }

                setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)
                setenv("MOSAIC_RUNNER_SLOT", String(identity.slotIndex), 1)
                setenv("MOSAIC_RUNNER_GENERATION", String(generation), 1)
                setenv("MOSAIC_GUEST_EXECUTABLE_PATH", executableURL.path, 1)
                setenv("MOSAIC_GUEST_BUNDLE_PATH", guestBundleURL.path, 1)
                setenv("MOSAIC_GUEST_KIND", guestKind, 1)
                setenv("MOSAIC_GUEST_FRAME_KEY", requestID, 1)

                if !appleMobileGuest {
                    if getenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM") == nil {
                        setenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1", 1)
                    }
                    setenv("QT_DEBUG_PLUGINS", "1", 1)
                    setenv("QT_LOGGING_RULES", "qt.qpa.*=true", 1)

                    let openglShimPath = runnerBundleURL
                        .appendingPathComponent("Frameworks/MC.framework/MC").path
                    setenv("MOSAIC_OPENGL_SHIM_PATH", openglShimPath, 1)
                    let runnerFrameworksPath = runnerBundleURL
                        .appendingPathComponent("Frameworks", isDirectory: true).path
                    setenv("MOSAIC_RUNNER_FRAMEWORKS_PATH", runnerFrameworksPath, 1)
                }

                let previousWorkingDirectory = FileManager.default.currentDirectoryPath
                let guestWorkingDirectory = appleMobileGuest
                    ? guestBundleURL.path
                    : executableURL.deletingLastPathComponent().path
                guard FileManager.default.changeCurrentDirectoryPath(guestWorkingDirectory) else {
                    throw self.runnerError(
                        "Impossibile impostare la directory del guest: \(guestWorkingDirectory)"
                    )
                }
                defer { _ = FileManager.default.changeCurrentDirectoryPath(previousWorkingDirectory) }

                return try self.captureOutput(to: outputURL) {
                    if appleMobileGuest {
                        MosaicRunnerActivateNativeRuntimeBridge()
                    }
                    defer {
                        if appleMobileGuest {
                            MosaicRunnerShutdownNativeRuntimeBridge()
                        }
                    }

                    try? self.writeProgress(
                        phase: "running",
                        message: legacy32Guest
                            ? "Runner isolato; esecuzione ARM32 full-AOT sul window backend Mosaic…"
                            : (nativeMobileGuest
                                ? "Runner isolato; bootstrap UIKit dell'app sul window backend Mosaic…"
                                : "Runner isolato; caricamento del guest…"),
                        startedAt: startedAt,
                        to: responseURL
                    )

                    let loadedShims: [String]
                    if legacy32Guest {
                        loadedShims = ["Legacy32[AOT]", "UIKit[bridge]", "WindowBackend[shared]"]
                    } else if nativeMobileGuest {
                        loadedShims = ["UIKit[native]", "WindowBackend[shared]"]
                    } else {
                        loadedShims = self.installCompatibilityShims()
                    }
                    let prelude = "[MosaicRunner] slot=\(identity.slotIndex) generation=\(generation) mode=\(guestKind) cwd=\(guestWorkingDirectory) shim=\(loadedShims.joined(separator: ","))\n"
                    prelude.withCString { bytes in
                        _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                    }

                    if legacy32Guest {
                        let runtimeDirectory = guestBundleURL
                            .appendingPathComponent(".MosaicRuntime", isDirectory: true)
                        let artifactURL = runtimeDirectory.appendingPathComponent("guest.mo32")
                        let metadataURL = runtimeDirectory.appendingPathComponent("legacy32.plist")
                        guard let metadata = NSDictionary(contentsOf: metadataURL) as? [String: Any],
                              let mainGuestPath = metadata["mainGuestPath"] as? String,
                              !mainGuestPath.isEmpty
                        else {
                            throw self.runnerError("Manifest Legacy32 mancante o non valido.")
                        }
                        guard FileManager.default.fileExists(atPath: artifactURL.path) else {
                            throw self.runnerError("Artifact .mo32 non presente nella runner generation.")
                        }

                        let argumentStrings = [mainGuestPath] + guestArguments
                        var arguments: [UnsafeMutablePointer<CChar>?] = []
                        arguments.reserveCapacity(argumentStrings.count + 1)
                        for value in argumentStrings {
                            guard let duplicated = strdup(value) else {
                                for argument in arguments { free(argument) }
                                throw self.runnerError("Memoria insufficiente durante la preparazione di argv Legacy32.")
                            }
                            arguments.append(duplicated)
                        }
                        defer { for argument in arguments { free(argument) } }
                        arguments.append(nil)

                        try self.writeProgress(
                            phase: "running",
                            message: "Artifact AOT32 validato; entry ARMv7/Thumb avviata nel runner (main thread).",
                            startedAt: startedAt,
                            to: responseURL
                        )

                        var errorBytes = [CChar](repeating: 0, count: 4096)
                        let exitCode: Int32 = arguments.withUnsafeMutableBufferPointer { argumentBuffer in
                            errorBytes.withUnsafeMutableBufferPointer { errorBuffer in
                                guestBundleURL.path.withCString { bundlePath in
                                    artifactURL.path.withCString { artifactPath in
                                        executableURL.path.withCString { carrierPath in
                                            mainGuestPath.withCString { guestPath in
                                                MosaicLegacy32RunPreparedGuest(
                                                    bundlePath,
                                                    artifactPath,
                                                    carrierPath,
                                                    guestPath,
                                                    Int32(argumentStrings.count),
                                                    argumentBuffer.baseAddress,
                                                    errorBuffer.baseAddress,
                                                    errorBuffer.count
                                                )
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        if exitCode == Int32.min {
                            let message = errorBytes.withUnsafeBufferPointer { buffer -> String in
                                guard let base = buffer.baseAddress, base.pointee != 0 else {
                                    return "Il runtime Legacy32 ha terminato senza diagnostica."
                                }
                                return String(cString: base)
                            }
                            throw self.runnerError("Legacy32: \(message)")
                        }
                        return exitCode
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
                    var symbol = dlsym(handle, "main")
                    var entrySource = "exported-main"
                    if symbol == nil {
                        symbol = executableURL.path.withCString {
                            MosaicAOTResolveGuestEntryPoint($0)
                        }
                        entrySource = "LC_MAIN"
                    }
                    guard let symbol else {
                        throw self.runnerError(
                            "Il guest non esporta main e non espone un LC_MAIN risolvibile."
                        )
                    }
                    let entryDiagnostic = "[MosaicRunner] entry source=\(entrySource)\n"
                    entryDiagnostic.withCString { bytes in
                        _ = write(STDERR_FILENO, bytes, strlen(bytes))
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
                    let glfwGetError = nativeMobileGuest ? nil : dlsym(handle, "glfwGetError").map {
                        unsafeBitCast($0, to: GuestGLFWGetError.self)
                    }

                    let argumentStrings = [executableURL.path] + guestArguments
                    var arguments: [UnsafeMutablePointer<CChar>?] = []
                    arguments.reserveCapacity(argumentStrings.count + 1)
                    for value in argumentStrings {
                        guard let duplicated = strdup(value) else {
                            for argument in arguments { free(argument) }
                            throw self.runnerError("Memoria insufficiente durante la preparazione di argv.")
                        }
                        arguments.append(duplicated)
                    }
                    defer { for argument in arguments { free(argument) } }
                    arguments.append(nil)
                    try self.writeProgress(
                        phase: "running",
                        message: nativeMobileGuest
                            ? "Entry point iOS/iPadOS avviato nel runner (main thread)."
                            : "Entry point avviato nel runner AOT (main thread).",
                        startedAt: startedAt,
                        to: responseURL
                    )
                    let argc = Int32(argumentStrings.count)
                    let exitCode = arguments.withUnsafeMutableBufferPointer { buffer in
                        entry(argc, buffer.baseAddress, environ)
                    }
                    if exitCode != 0, let glfwGetError {
                        var description: UnsafePointer<CChar>?
                        let errorCode = glfwGetError(&description)
                        let message = description.map { String(cString: $0) } ?? "nessuna descrizione"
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

    private func validatedGuestArguments(request: [AnyHashable: Any]) throws -> [String] {
        guard let rawArguments = request["guestArguments"] else { return [] }
        guard let arguments = rawArguments as? [String] else {
            throw runnerError("guestArguments deve essere un array di stringhe.")
        }
        guard arguments.count <= mosaicMaxGuestArgumentCount else {
            throw runnerError("Troppi argomenti guest (massimo \(mosaicMaxGuestArgumentCount)).")
        }

        var totalBytes = 0
        for argument in arguments {
            let bytes = argument.utf8.count
            guard !argument.utf8.contains(0) else {
                throw runnerError("Un argomento guest contiene un byte NUL.")
            }
            guard bytes <= mosaicMaxGuestArgumentLength else {
                throw runnerError("Un argomento guest supera il limite di \(mosaicMaxGuestArgumentLength) byte.")
            }
            guard totalBytes <= mosaicMaxGuestArgumentBytes - bytes else {
                throw runnerError("Gli argomenti guest superano il limite complessivo di \(mosaicMaxGuestArgumentBytes) byte.")
            }
            totalBytes += bytes
        }
        return arguments
    }

    private func resetPrivateGenerationState(
        generation: UInt64,
        nativeMobileGuest: Bool
    ) throws {
        let fileManager = FileManager.default
        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let root = nativeMobileGuest
            ? home.appendingPathComponent("MosaicRunner", isDirectory: true)
            : home.appendingPathComponent("Documents/MosaicRunner", isDirectory: true)
        if fileManager.fileExists(atPath: root.path) { try fileManager.removeItem(at: root) }

        if nativeMobileGuest {
            // Previous generations may have left these as symlinks into another
            // app's VFS data root. Remove the links/directories before staging;
            // configureNativeMobileDataContainer installs the new generation's
            // isolated bindings after the guest bundle is available.
            for name in ["Documents", "Library"] {
                let url = home.appendingPathComponent(name, isDirectory: true)
                if fileManager.fileExists(atPath: url.path) ||
                    (try? url.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) == true {
                    try? fileManager.removeItem(at: url)
                }
                try fileManager.createDirectory(at: url, withIntermediateDirectories: true)
            }
        }

        try fileManager.createDirectory(at: root, withIntermediateDirectories: true)
        try String(generation).write(
            to: root.appendingPathComponent("generation"),
            atomically: true,
            encoding: .utf8
        )
    }

    private func configureNativeMobileDataContainer(for guestBundleURL: URL) throws {
        let fileManager = FileManager.default
        let infoURL = guestBundleURL.appendingPathComponent("Info.plist")
        guard let info = NSDictionary(contentsOf: infoURL) as? [String: Any],
              let bundleIdentifier = info["CFBundleIdentifier"] as? String,
              !bundleIdentifier.isEmpty
        else {
            throw runnerError("Il bundle iOS/iPadOS non espone un CFBundleIdentifier valido.")
        }
        guard let vfsContainer = fileManager.containerURL(
            forSecurityApplicationGroupIdentifier: mosaicVFSAppGroupIdentifier
        ) else {
            throw runnerError("Il VFS condiviso non è disponibile nella runner slot.")
        }

        let vfsRoot = vfsContainer.appendingPathComponent("MosaicVFS", isDirectory: true)
        let indexURL = vfsRoot
            .appendingPathComponent("Applications", isDirectory: true)
            .appendingPathComponent(".library.json")
        guard let indexData = try? Data(contentsOf: indexURL),
              let records = try? JSONSerialization.jsonObject(with: indexData) as? [[String: Any]],
              let record = records.first(where: {
                  ($0["bundleIdentifier"] as? String) == bundleIdentifier &&
                  (($0["guestKind"] as? NSNumber)?.intValue ?? 0) == 1
              }),
              let entryID = record["id"] as? String,
              !entryID.isEmpty
        else {
            throw runnerError("Metadata AppData non trovati per \(bundleIdentifier).")
        }

        let dataRoot = vfsRoot
            .appendingPathComponent("AppData", isDirectory: true)
            .appendingPathComponent(entryID, isDirectory: true)
        let persistentDocuments = dataRoot.appendingPathComponent("Documents", isDirectory: true)
        let persistentLibrary = dataRoot.appendingPathComponent("Library", isDirectory: true)
        let persistentTemporary = dataRoot.appendingPathComponent("tmp", isDirectory: true)
        for directory in [
            persistentDocuments,
            persistentLibrary,
            persistentLibrary.appendingPathComponent("Caches", isDirectory: true),
            persistentLibrary.appendingPathComponent("Preferences", isDirectory: true),
            persistentTemporary,
        ] {
            try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        }

        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let privateDocuments = home.appendingPathComponent("Documents", isDirectory: true)
        let privateLibrary = home.appendingPathComponent("Library", isDirectory: true)
        for (privateURL, persistentURL) in [
            (privateDocuments, persistentDocuments),
            (privateLibrary, persistentLibrary),
        ] {
            try? fileManager.removeItem(at: privateURL)
            try fileManager.createSymbolicLink(at: privateURL, withDestinationURL: persistentURL)
        }

        setenv("HOME", dataRoot.path, 1)
        setenv("CFFIXED_USER_HOME", dataRoot.path, 1)
        setenv("TMPDIR", persistentTemporary.path, 1)
        setenv("MOSAIC_GUEST_DATA_PATH", dataRoot.path, 1)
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
        let crashLogFD = open(url.path, O_WRONLY | O_APPEND | O_CLOEXEC)
        guard crashLogFD >= 0 else { throw runnerError("Impossibile aprire il log del runner.") }
        let savedStdout = dup(STDOUT_FILENO)
        let savedStderr = dup(STDERR_FILENO)
        guard savedStdout >= 0, savedStderr >= 0 else {
            close(crashLogFD)
            throw runnerError("Impossibile catturare stdout/stderr del guest.")
        }

        fflush(nil)
        setvbuf(stdout, nil, _IONBF, 0)
        setvbuf(stderr, nil, _IONBF, 0)
        dup2(crashLogFD, STDOUT_FILENO)
        dup2(crashLogFD, STDERR_FILENO)
        installCrashLogging(to: crashLogFD)

        let banner: StaticString = "[MosaicRunner] stream attivo: stdout/stderr del guest canalizzati\n"
        banner.withUTF8Buffer { bytes in
            if let base = bytes.baseAddress { _ = write(crashLogFD, base, bytes.count) }
        }

        let mainProbe = MainThreadProbe()
        mainProbe.arm(period: 5.0)
        defer { mainProbe.stop() }
        let startedTick = Date()
        let heartbeat = DispatchSource.makeTimerSource(queue: .global(qos: .utility))
        heartbeat.schedule(deadline: .now() + 5.0, repeating: 5.0)
        heartbeat.setEventHandler {
            let elapsed = Int(Date().timeIntervalSince(startedTick))
            let availableMB = os_proc_available_memory() / (1024 * 1024)
            let residentMB = mosaicResidentMemoryMB()
            let line = "[MosaicRunner] heartbeat t=\(elapsed)s rss=\(residentMB)MB avail=\(availableMB)MB main=\(mainProbe.count)\n"
            line.withCString { bytes in _ = write(crashLogFD, bytes, strlen(bytes)) }
        }
        heartbeat.resume()

        defer {
            heartbeat.cancel()
            fflush(nil)
            restoreCrashLogging()
            dup2(savedStdout, STDOUT_FILENO)
            dup2(savedStderr, STDERR_FILENO)
            close(savedStdout)
            close(savedStderr)
            close(crashLogFD)
        }

        do {
            return try run()
        } catch {
            let diagnostic = "[MosaicRunner] runner error: \(error.localizedDescription)\n"
            diagnostic.withCString { bytes in _ = write(STDERR_FILENO, bytes, strlen(bytes)) }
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
        executableRelativePath: String,
        nativeMobileGuest: Bool
    ) throws -> URL {
        let fileManager = FileManager.default
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "._-"))
        guard !cacheKey.isEmpty,
              cacheKey.unicodeScalars.allSatisfy({ allowed.contains($0) }),
              !executableRelativePath.hasPrefix("/"),
              !executableRelativePath.split(separator: "/").contains("..")
        else {
            throw runnerError("Percorso del bundle guest non valido.")
        }

        let sourceBundle = URL(fileURLWithPath: sourceBundlePath, isDirectory: true).standardizedFileURL
        let allowedSourceRoot = groupURL
            .appendingPathComponent("MosaicRunner/bundles", isDirectory: true)
            .standardizedFileURL.path + "/"
        guard sourceBundle.path.hasPrefix(allowedSourceRoot) else {
            throw runnerError("Il bundle guest non proviene dal contenitore della runner slot.")
        }

        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
        let bundlesRoot = (nativeMobileGuest
            ? home.appendingPathComponent("MosaicRunner", isDirectory: true)
            : home.appendingPathComponent("Documents/MosaicRunner", isDirectory: true))
            .appendingPathComponent("Bundles", isDirectory: true)
        let destinationRoot = bundlesRoot.appendingPathComponent(cacheKey, isDirectory: true)
        let destinationBundle = destinationRoot.appendingPathComponent("Guest.app", isDirectory: true)
        let destinationExecutable = destinationBundle.appendingPathComponent(executableRelativePath)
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

        try fileManager.setAttributes([.posixPermissions: 0o755], ofItemAtPath: destinationExecutable.path)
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
            guard FileManager.default.fileExists(atPath: candidate) else { continue }
            if let providerHandle = dlopen(candidate, RTLD_NOW | RTLD_GLOBAL) {
                let frameworkURL = URL(fileURLWithPath: candidate).deletingLastPathComponent()
                let isCoreGraphicsProvider = candidate.hasSuffix("/MT.framework/MT")
                let coreGraphicsSymbol = isCoreGraphicsProvider &&
                    dlsym(providerHandle, "CGDisplayMirrorsDisplay") != nil ? "symbol" : ""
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
                let reason = dlerror().map { String(cString: $0) } ?? "dyld non ha fornito dettagli"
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
        for (signalNumber, previous) in mosaicCrashOld { signal(signalNumber, previous) }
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
