import Darwin
import Foundation

private let mosaicAppGroupIdentifier = "group.dev.mosaic.shared"

// File-scope crash diagnostics: gli handler di segnale sono @convention(c) e
// non possono catturare stato, quindi fd e vecchie disposizioni sono globali.
// nonisolated(unsafe): accesso solo dal thread del guest.
nonisolated(unsafe) private var mosaicCrashLogFD: Int32 = -1
nonisolated(unsafe) private var mosaicCrashOld: [Int32: (@convention(c) (Int32) -> Void)?] = [:]
// Chromium uses `brk #0` for CHECK/NOTREACHED failures in static
// initializers. Capture SIGTRAP as well as the usual fatal signals so the
// runner log contains the failing phase instead of only a lost heartbeat.
private let mosaicCrashSignals: [Int32] = [SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGTRAP]

private let mosaicCrashHandler: @convention(c) (Int32) -> Void = { signal in
    let fd = mosaicCrashLogFD
    guard fd >= 0 else { return }
    let header = "[MosaicRunner] segnale \(signal) nel processo guest; backtrace:\n"
    header.withCString { bytes in
        _ = write(fd, bytes, strlen(bytes))
    }
    var frames = [UnsafeMutableRawPointer?](repeating: nil, count: 64)
    let count = backtrace(&frames, 64)
    backtrace_symbols_fd(&frames, count, fd)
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
                // MemDBG's ImGui loader opens the desktop OpenGL.framework
                // path directly. Point the dlopen interposer at the signed
                // compatibility framework bundled inside this appex.
                let openglShimPath = Bundle.main.bundleURL
                    .appendingPathComponent("Frameworks/MC.framework/MC").path
                setenv("MOSAIC_OPENGL_SHIM_PATH", openglShimPath, 1)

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

                // Precarica tutti gli shim con RTLD_GLOBAL. Diversi framework
                // desktop (in particolare GLFW/HIToolbox) risolvono funzioni
                // anche tramite dlsym(NULL, ...), non solo col binding dyld a
                // due livelli del guest.
                let loadedShims = self.installCompatibilityShims()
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
                // Chromium (Brave) in un'estensione iOS non può spawnare i
                // child process (zygote/GPU/renderer): posix_spawn è vietato
                // dal sandbox. --single-process evita ogni spawning;
                // --no-sandbox evita la sandbox Seatbelt macOS;
                // --enable-logging=stderr affida a stderr (canalizzato nel
                // log) i log di init del browser.
                // --disable-breakpad: senza, Crashpad/Breakpad installa i
                // propri handler e cancella i nostri handler diagnostici.
                // --js-flags plafona l'heap V8: single-process dentro un'appex
                // viene ucciso da jetsam molto prima della VRAM desktop.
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
                return try self.captureOutput(to: outputURL) {
                    let prelude = "[MosaicRunner] cwd=\(guestWorkingDirectory) shim=\(loadedShims.joined(separator: ","))\n"
                    prelude.withCString { bytes in
                        _ = write(STDOUT_FILENO, bytes, strlen(bytes))
                    }
                    let exitCode = arguments.withUnsafeMutableBufferPointer { buffer in
                        entry(1, buffer.baseAddress)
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
        try Data().write(to: url, options: .atomic)
    }

    private func captureOutput(to url: URL, run: () -> Int32) throws -> Int32 {
        let output = try FileHandle(forWritingTo: url)
        let pipe = Pipe()
        let savedStdout = dup(STDOUT_FILENO)
        let savedStderr = dup(STDERR_FILENO)
        guard savedStdout >= 0, savedStderr >= 0 else {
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

        // Un crash silenzioso del guest (SEGV/BUS/ABORT/ILL) non produce
        // alcun output: installa handler che scrivono segnale + backtrace nel
        // file di log prima di uscire, così l'host non vede solo un
        // "heartbeat perso" senza motivo.
        installCrashLogging(to: output.fileDescriptor)
        defer { restoreCrashLogging() }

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

        let exitCode = run()
        heartbeat.cancel()
        fflush(nil)
        dup2(savedStdout, STDOUT_FILENO)
        dup2(savedStderr, STDERR_FILENO)
        close(savedStdout)
        close(savedStderr)
        try? pipe.fileHandleForWriting.close()
        // Give the readability handler one scheduling turn to drain the final
        // bytes before publishing the completed response.
        usleep(20_000)
        pipe.fileHandleForReading.readabilityHandler = nil
        outputLock.lock()
        try? output.synchronize()
        outputLock.unlock()
        try? output.close()
        return exitCode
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
            bundledFrameworksURL.appendingPathComponent("MI.framework/MI").path,
            bundledFrameworksURL.appendingPathComponent("MH.framework/MH").path,
            bundledFrameworksURL.appendingPathComponent("M8.framework/M8").path,
            bundledFrameworksURL.appendingPathComponent("MQ.framework/MQ").path,
            bundledFrameworksURL.appendingPathComponent("MS.framework/MS").path,
            bundledFrameworksURL.appendingPathComponent("MT.framework/MT").path,
            bundledFrameworksURL.appendingPathComponent("MZ.framework/MZ").path,
            bundledFrameworksURL.appendingPathComponent("MHIT.framework/MHIT").path,
            bundledFrameworksURL.appendingPathComponent("MosaicIOKitShim.framework/MosaicIOKitShim").path,
        ]
        var loaded: [String] = []
        for candidate in shimCandidates {
            guard FileManager.default.fileExists(atPath: candidate) else {
                continue
            }
            if dlopen(candidate, RTLD_LAZY | RTLD_GLOBAL) != nil {
                let frameworkURL = URL(fileURLWithPath: candidate).deletingLastPathComponent()
                if let bundle = Bundle(url: frameworkURL) {
                    loadedCompatibilityBundles.append(bundle)
                    let identifier = bundle.bundleIdentifier ?? "-"
                    loaded.append("\(frameworkURL.deletingPathExtension().lastPathComponent)[\(identifier)]")
                } else {
                    loaded.append(URL(fileURLWithPath: candidate).deletingPathExtension().lastPathComponent)
                }
            }
        }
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
