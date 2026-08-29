/*
 * Mosaic — AOT guest runner extension
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: loads prepared guest images and provides their process ABI bridge.
 * Changelog:
 * - 2026-08-28 — pass the process environment to guest main entry points.
 * - 2026-08-28 — disable Qt's macOS foreground transform inside iOS guests.
 * - 2026-08-28 — append a post-signal backtrace to persistent guest logs.
 */

import Darwin
import Foundation

private let mosaicAppGroupIdentifier = "group.dev.mosaic.shared"

// The signal handler only reads this descriptor and writes a static record.
// Keep it outside the handler closure because @convention(c) closures cannot
// capture Swift state.
nonisolated(unsafe) private var mosaicCrashLogFD: Int32 = -1
nonisolated(unsafe) private var mosaicCrashOld: [Int32: (@convention(c) (Int32) -> Void)?] = [:]
// Chromium uses `brk #0` for CHECK/NOTREACHED failures in static
// initializers. Capture SIGTRAP as well as the usual fatal signals so the
// runner log contains the failing phase instead of only a lost heartbeat.
private let mosaicCrashSignals: [Int32] = [SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP]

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
        let stackHeader = "[MosaicRunner] crash backtrace:\n"
        stackHeader.withCString { bytes in
            _ = write(fd, bytes, strlen(bytes))
        }
        // `backtrace_symbols_fd` writes directly to the already-open append
        // descriptor and does not require allocating symbol strings in the
        // signal path. This keeps the post-mortem record useful even when the
        // guest faults inside a dynamic-loader callback.
        withUnsafeTemporaryAllocation(of: UnsafeMutableRawPointer?.self, capacity: 64) { frames in
            let frameCount = backtrace(frames.baseAddress, Int32(frames.count))
            if frameCount > 0 {
                backtrace_symbols_fd(frames.baseAddress, frameCount, fd)
            }
        }
        _ = fsync(fd)
    }
    _exit(128 + signal)
}

// Probe sul main thread del guest: se smette di rispondere mentre heartbeat
// continua, il processo è vivo ma bloccato (deadlock/watchdog), se muore tutto
// insieme è SIGKILL (jetsam). I timer su .main vengono serviti solo se il
// run loop della main queue avanza, quindi il contatore distingue i due casi.
// La protezione è interna (NSLock), quindi @unchecked Sendable.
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

/// Resident set size of the runner process. `os_proc_available_memory()` is
/// useful for jetsam diagnostics but is not the amount owned by this guest;
/// logging both values makes memory growth and system pressure distinguishable.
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
    // Keep CFBundle objects alive for the duration of the guest. dlopen() is
    // enough for dyld symbol binding, but APIs such as
    // CFBundleGetBundleWithIdentifier (used by GLFW NSGL/TIS) consult the
    // CoreFoundation bundle registry and may not see a bare dlopen handle.
    private var loadedCompatibilityBundles: [Bundle] = []

    func beginRequest(with context: NSExtensionContext) {
        guard
            let item = context.inputItems.first as? NSExtensionItem,
            let request = item.userInfo,
            let requestID = request["requestID"] as? String,
            let sourceBundlePath = request["guestBundlePath"] as? String,
            let bundleCacheKey = request["bundleCacheKey"] as? String,
            let executableRelativePath = request["executableRelativePath"] as? String,
            let groupURL = FileManager.default.containerURL(
                forSecurityApplicationGroupIdentifier: mosaicAppGroupIdentifier
            )
        else {
            context.cancelRequest(withError: runnerError("Richiesta runner non valida."))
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
            try prepareOutput(at: outputURL)
            try writeProgress(
                phase: "staging",
                message: "Preparazione del guest nel runner…",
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
            // Un'app macOS viene caricata e avviata dal thread principale. In
            // particolare Chromium registra oggetti Objective-C e crea il
            // message loop durante i costruttori statici: farlo sulla coda
            // globale di PlugInKit può trasformare un accesso main-thread-only
            // in un CHECK/BRK (SIGTRAP) prima ancora di entrare in main().
            // Esegui quindi dlopen + entry sul main thread dell'appex, che è
            // anche il thread su cui il bridge AppKit emulato gestisce l'event
            // loop. Il blocco resta sincrono: la risposta XPC viene pubblicata
            // solo quando il guest termina davvero.
            let runGuest: () throws -> Int32 = {
                setenv("MOSAIC_GUEST_EXECUTABLE_PATH", executableURL.path, 1)
                let guestBundleURL = executableURL
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                    .deletingLastPathComponent()
                setenv("MOSAIC_GUEST_BUNDLE_PATH", guestBundleURL.path, 1)
                // The OpenGL compatibility surface publishes framebuffer PNGs
                // in the shared app-group container. Use the request UUID as
                // a stable, collision-free filename so the host can consume
                // the latest frame while the guest event loop is alive.
                setenv("MOSAIC_GUEST_FRAME_KEY", requestID, 1)
                // Qt's Cocoa plugin calls TransformProcessType for plain
                // macOS executables. That Process Manager operation has no
                // iOS equivalent and the compatibility symbol is intentionally
                // inert; skip the transition so Cocoa can continue into its
                // screen/event initialization on the iOS host.
                if getenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM") == nil {
                    setenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM", "1", 1)
                }
                // Qt otherwise collapses all platform-plugin load failures to
                // the generic "cocoa was found" message. Keep its loader
                // diagnostics in the persistent per-run log.
                setenv("QT_DEBUG_PLUGINS", "1", 1)
                setenv("QT_LOGGING_RULES", "qt.qpa.*=true", 1)
                if let guestEnvironment = request["guestEnvironment"] as? [String: String] {
                    for (key, value) in guestEnvironment {
                        setenv(key, value, 1)
                    }
                }
                // MemDBG's ImGui loader opens the desktop OpenGL.framework
                // path directly. Point the dlopen interposer at the signed
                // compatibility framework bundled inside this appex.
                let openglShimPath = Bundle.main.bundleURL
                    .appendingPathComponent("Frameworks/MC.framework/MC").path
                setenv("MOSAIC_OPENGL_SHIM_PATH", openglShimPath, 1)
                // Compatibility providers are immutable, signed images owned
                // by this runner extension rather than guest executables.
                // Keep them inside the strict executable policy without
                // widening the guest bundle root to the host application.
                setenv("MOSAIC_SANDBOX_RUNTIME_ROOT", Bundle.main.bundleURL.path, 1)

                // Le app macOS cercano spesso asset relativi all'eseguibile.
                // MemDBG, per esempio, distribuisce manifest e repository in
                // Contents/MacOS. Mantieni quella directory anche durante i
                // costruttori statici eseguiti da dlopen().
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
                    // Install output capture and crash diagnostics before
                    // loading any guest image. Static initializers run during
                    // dlopen and must be covered by the same run record.
                    try? self.writeProgress(
                        phase: "running",
                        message: "Runner isolato; caricamento del guest…",
                        startedAt: startedAt,
                        to: responseURL
                    )

                    // Load compatibility providers globally. Some desktop
                    // frameworks resolve symbols through dlsym(NULL, ...).
                    let loadedShims = self.installCompatibilityShims()
                    let prelude = "[MosaicRunner] cwd=\(guestWorkingDirectory) shim=\(loadedShims.joined(separator: ","))\n"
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
                    // Chromium cannot spawn child processes inside an iOS
                    // extension. These flags keep startup in one process and
                    // route browser diagnostics to the persistent log.
                    let diagnosticFlags = [
                        "--single-process",
                        "--no-sandbox",
                        "--enable-logging=stderr",
                        "--disable-breakpad",
                        "--js-flags=--max-old-space-size=512",
                    ]
                    var arguments: [UnsafeMutablePointer<CChar>?] = [argument]
                    defer {
                        for flag in arguments.dropFirst() {
                            free(flag)
                        }
                    }
                    for flag in diagnosticFlags {
                        arguments.append(strdup(flag))
                    }
                    arguments.append(nil)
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
            ], to: responseURL)
            context.completeRequest(returningItems: nil)
        } catch {
            try? writeResponse([
                "state": "error",
                "title": "Avvio guest fallito",
                "message": error.localizedDescription,
            ], to: responseURL)
            context.cancelRequest(withError: error)
        }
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
        let crashLogFD = open(url.path, O_WRONLY | O_APPEND)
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

        // Sia il drain del pipe sia l'heartbeat scrivono sullo stesso file:
        // serializza con un lock (FileHandle non è thread-safe).
        let outputLock = NSLock()
        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            guard !data.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            outputLock.lock()
            try? output.write(contentsOf: data)
            try? output.synchronize()
            outputLock.unlock()
        }

        fflush(nil)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDOUT_FILENO)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDERR_FILENO)

        // Install before invoking any guest code, including static initializers
        // reached by dlopen. The crash path writes to an independent O_APPEND
        // descriptor, so it cannot race FileHandle's current offset.
        installCrashLogging(to: crashLogFD)

        // Marker iniziale: attesta end-to-end che lo streaming host->runner
        // funziona (l'host lo mostra in console se il tail è attivo).
        outputLock.lock()
        try? output.write(contentsOf: Data("[MosaicRunner] stream attivo: stdout/stderr del guest canalizzati\n".utf8))
        try? output.synchronize()
        outputLock.unlock()

        // Heartbeat: un guest GUI (es. Chromium) può vivere in un event loop
        // senza scrivere nulla per molto tempo. Un tick periodico sul file di
        // output permette all'host di distinguere "guest silenzioso ma vivo"
        // da "processo morto" (crash/exit brusco) anche senza risposta finale.
        // Il tick include RSS del runner, memoria disponibile e contatore della
        // probe del main thread: una crescita dell'RSS con memoria disponibile
        // in calo punta a jetsam, un contatore fermo ma process vivo a
        // deadlock/watchdog. SIGKILL non è intercettabile: questa telemetria
        // nel file di log è l'unica traccia post-mortem disponibile.
        let mainProbe = MainThreadProbe()
        mainProbe.arm(period: 5.0)
        defer { mainProbe.stop() }
        let startedTick = Date()
        let heartbeat = DispatchSource.makeTimerSource(queue: .global(qos: .utility))
        heartbeat.schedule(deadline: .now() + 5.0, repeating: 5.0)
        heartbeat.setEventHandler {
            let elapsed = Int(Date().timeIntervalSince(startedTick))
            // Megabyte disponibili per il processo corrente (soglia jetsam).
            let availableMB = os_proc_available_memory() / (1024 * 1024)
            let residentMB = mosaicResidentMemoryMB()
            outputLock.lock()
            try? output.write(contentsOf: Data("[MosaicRunner] heartbeat t=\(elapsed)s rss=\(residentMB)MB avail=\(availableMB)MB main=\(mainProbe.count)\n".utf8))
            try? output.synchronize()
            outputLock.unlock()
        }
        heartbeat.resume()

        defer {
            heartbeat.cancel()
            fflush(nil)
            dup2(savedStdout, STDOUT_FILENO)
            dup2(savedStderr, STDERR_FILENO)
            close(savedStdout)
            close(savedStderr)
            try? pipe.fileHandleForWriting.close()
            // Give the readability handler one scheduling turn to drain the
            // final bytes before the output handle is closed.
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
              cacheKey.unicodeScalars.allSatisfy({ allowed.contains($0) }),
              !executableRelativePath.hasPrefix("/"),
              !executableRelativePath.split(separator: "/").contains("..")
        else {
            throw runnerError("Percorso del bundle guest non valido.")
        }

        let sourceBundle = URL(fileURLWithPath: sourceBundlePath, isDirectory: true)
            .standardizedFileURL
        let allowedSourceRoot = groupURL
            .appendingPathComponent("MosaicRunner/bundles", isDirectory: true)
            .standardizedFileURL.path + "/"
        guard sourceBundle.path.hasPrefix(allowedSourceRoot) else {
            throw runnerError("Il bundle guest non proviene dal contenitore condiviso.")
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
            // Both containers live on the same APFS volume. Foundation uses
            // clone/copyfile where possible, so the 400+ MB Chromium resources
            // are paid once and subsequent launches reuse this directory.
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
            // Load the AppKit provider before any guest image. Window guests
            // bind their Objective-C classes and NSApp global during startup;
            // resolving that surface lazily through @rpath is not reliable in
            // an app-extension process.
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
            // Resolve provider imports before the guest is loaded. A number
            // of desktop SDK symbols are optional on iOS but mandatory in a
            // guest's two-level namespace; leaving them lazy can preserve a
            // null lazy pointer even when the typed provider is present.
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

    // MARK: - Crash diagnostics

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
