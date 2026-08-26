import Darwin
import Foundation

private let mosaicAppGroupIdentifier = "group.dev.mosaic.shared"

final class MosaicAOTRunnerHandler: NSObject, NSExtensionRequestHandling {
    func beginRequest(with context: NSExtensionContext) {
        guard
            let item = context.inputItems.first as? NSExtensionItem,
            let request = item.userInfo,
            let requestID = request["requestID"] as? String,
            let sourcePath = request["guestPath"] as? String,
            let executableName = request["executableName"] as? String,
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
            let executableURL = try stageExecutable(
                sourcePath: sourcePath,
                requestID: requestID,
                executableName: executableName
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

    private func stageExecutable(
        sourcePath: String,
        requestID: String,
        executableName: String
    ) throws -> URL {
        let fileManager = FileManager.default
        let directory = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
            .appendingPathComponent("Documents/MosaicRunner", isDirectory: true)
            .appendingPathComponent(requestID, isDirectory: true)
            .appendingPathComponent("Guest.app/Contents/MacOS", isDirectory: true)
        try fileManager.createDirectory(
            at: directory,
            withIntermediateDirectories: true
        )
        let safeName = URL(fileURLWithPath: executableName).lastPathComponent
        let destination = directory.appendingPathComponent(safeName)
        if fileManager.fileExists(atPath: destination.path) {
            try fileManager.removeItem(at: destination)
        }
        try fileManager.copyItem(
            at: URL(fileURLWithPath: sourcePath),
            to: destination
        )
        try fileManager.setAttributes(
            [.posixPermissions: 0o755],
            ofItemAtPath: destination.path
        )
        return destination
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
