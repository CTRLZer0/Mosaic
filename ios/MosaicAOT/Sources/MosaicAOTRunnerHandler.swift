import Darwin
import Foundation

private let mosaicAppGroupIdentifier = "group.dev.mosaic.shared"

final class MosaicAOTRunnerHandler: NSObject, NSExtensionRequestHandling {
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
            setenv("MOSAIC_GUEST_EXECUTABLE_PATH", executableURL.path, 1)
            try writeProgress(
                phase: "dlopen",
                message: "Firma accettata; caricamento Mach-O con dyld…",
                startedAt: startedAt,
                to: responseURL
            )
            guard let handle = dlopen(executableURL.path, RTLD_LAZY | RTLD_GLOBAL) else {
                let reason = dlerror().map { String(cString: $0) }
                    ?? "dyld non ha fornito dettagli."
                throw runnerError("dlopen: \(reason)")
            }
            try writeProgress(
                phase: "symbols",
                message: "Mach-O caricato; ricerca dell’entry point…",
                startedAt: startedAt,
                to: responseURL
            )
            guard let symbol = dlsym(handle, "main") else {
                throw runnerError("Il guest non esporta il simbolo main.")
            }

            typealias GuestMain = @convention(c) (
                Int32,
                UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>?
            ) -> Int32
            let entry = unsafeBitCast(symbol, to: GuestMain.self)
            let argument = strdup(executableURL.path)
            defer { free(argument) }
            var arguments: [UnsafeMutablePointer<CChar>?] = [argument, nil]
            try writeProgress(
                phase: "running",
                message: "Entry point avviato nel runner AOT.",
                startedAt: startedAt,
                to: responseURL
            )
            let exitCode = try captureOutput(to: outputURL) {
                arguments.withUnsafeMutableBufferPointer { buffer in
                    entry(1, buffer.baseAddress)
                }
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

        pipe.fileHandleForReading.readabilityHandler = { handle in
            let data = handle.availableData
            guard !data.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            try? output.write(contentsOf: data)
            try? output.synchronize()
        }

        fflush(nil)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDOUT_FILENO)
        dup2(pipe.fileHandleForWriting.fileDescriptor, STDERR_FILENO)
        let exitCode = run()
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
        try? output.synchronize()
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

    private func runnerError(_ message: String) -> NSError {
        NSError(
            domain: "dev.mosaic.runner",
            code: 1,
            userInfo: [NSLocalizedDescriptionKey: message]
        )
    }
}
